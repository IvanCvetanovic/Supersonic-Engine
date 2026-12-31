#include "renderer/VulkanRenderer.hpp"
#include "core/ShadowQualityControl.hpp"
#include "core/SceneDepthControl.hpp"

#include <chrono>
#include "core/Activation.hpp"
#include "core/UIFonts.hpp"
#include "core/Profiler.hpp"
#include "core/RenderSettings.hpp"
#include "core/ShaderNumbers.hpp"
#include "core/SurfaceClock.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/Log.hpp"

#include "core/AnimationBudget.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Lod.hpp"
#include "core/RenderSystem.hpp"
#include "core/EffectsWorld.hpp"
#include "core/MaterialSystem.hpp"
#include "core/LightSelection.hpp"
#include "core/VisionPresentation.hpp"
#include "core/CameraViews.hpp"
#include "core/ClusterGrid.hpp"
#include "core/WorldShapes.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/EnvironmentCache.hpp"
#include "core/AssetPrefetch.hpp"
#include "core/Components.hpp"
#include "core/EcsUtils.hpp"
#include "core/ImagePixels.hpp"


#include "imgui.h"
#if SUPERSONIC_WINDOW_GLFW
#include "backends/imgui_impl_glfw.h"
#endif
#include "backends/imgui_impl_vulkan.h"
#include "ImGuizmo.h"
#include "renderer/WindowOverlay.hpp"
#include "renderer/FogHeight.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace Supersonic {

// The counts core/ShadowSettings.hpp states, so that its memory figure is this renderer's.
static_assert(ShadowSettings::kSunLayers == kShadowCascadeCount && ShadowSettings::kPointCasters == PointShadow::kMaxShadowCasters &&
              ShadowSettings::kSpotCasters == SpotLight::kMaxShadowCasters);
// The largest budget's passes fit the cache that remembers them: a pass past it would be asked for an index it does not hold.
static_assert(kShadowCascadeCount + PointShadow::kMaxShadowCasters * PointShadow::kFaceCount + SpotLight::kMaxShadowCasters <= ShadowCache::kMaxPasses);

VulkanRenderer::VulkanRenderer(VulkanDevice& device, VulkanSwapchain& swapchain, Window& window,
                               UiStyleCallback styleUi, uint32_t shadowResolution, std::string pipelineCachePath, uint32_t skinPaletteMatrices)
    : VulkanRenderer(device, swapchain, window, std::move(styleUi), ShadowSettings::Resolve(shadowResolution, 0),
                     std::move(pipelineCachePath), skinPaletteMatrices) {}

VulkanRenderer::VulkanRenderer(VulkanDevice& device, VulkanSwapchain& swapchain, Window& window, UiStyleCallback styleUi,
                               const ShadowMapSizes& shadowSizes, std::string pipelineCachePath, uint32_t skinPaletteMatrices)
    : VulkanRenderer(device, swapchain, window, std::move(styleUi), shadowSizes, ShadowCasterBudget{}, std::move(pipelineCachePath),
                     skinPaletteMatrices) {}

VulkanRenderer::VulkanRenderer(VulkanDevice& device, VulkanSwapchain& swapchain, Window& window, UiStyleCallback styleUi,
                               const ShadowMapSizes& shadowSizes, const ShadowCasterBudget& shadowBudget, std::string pipelineCachePath,
                               uint32_t skinPaletteMatrices)
    : m_styleUi(std::move(styleUi)), m_deviceRef(device), m_swapchainRef(swapchain),
      m_windowRef(window), m_pipelineCachePath(std::move(pipelineCachePath)) {

    const SkinPalette::Capacity palette = SkinPalette::Resolve(
        skinPaletteMatrices, m_deviceRef.GetPhysicalDevice().getProperties().limits.maxStorageBufferRange);
    m_paletteCapacity = palette.matrices;
    if (palette.clamped != nullptr) {
        SUPERSONIC_LOG_WARN("VulkanRenderer") << "The joint palette of " << skinPaletteMatrices << " matrices was " << palette.clamped
                                             << ": " << m_paletteCapacity << "." << std::endl;
    }

    // The first thing, so that every pipeline built from here on can use it: the scene target (made by the editor layer
    // before the scene pipelines exist) hands this cache to its bloom chain, which until now got a null one and compiled
    // three pipelines from SPIR-V at every launch and at every resize of the target; ImGui's pipeline did the same at
    // every launch. A cache can only make creation faster (a stale one is discarded by its header check).
    m_pipelineCache = std::make_unique<PipelineCache>(m_deviceRef, m_pipelineCachePath);

    createRenderPass();
    createFramebuffers();
    createCommandPool();
    createCommandBuffers();
    createSyncObjects();

    m_meshRegistry = std::make_unique<MeshRegistry>(m_deviceRef, m_commandPool);
    // Nothing is said for the default sizes: a run that states none prints what it always printed. A stated size says what it costs and nothing about what the game
    // casts: a phone game states small maps because it casts none, and --shadow-maps states large ones to measure them.
    if (!(shadowSizes == ShadowMapSizes{})) {
        const uint64_t mib = ShadowSettings::MemoryBytes(shadowSizes, ShadowSettings::ClampBudget(shadowBudget)) / (1024 * 1024);
        if (shadowSizes.sun == shadowSizes.point && shadowSizes.sun == shadowSizes.spot) {
            SUPERSONIC_LOG_INFO("VulkanRenderer") << "Shadow maps at " << shadowSizes.sun << "x" << shadowSizes.sun << " (" << mib << " MiB).";
        } else {
            SUPERSONIC_LOG_INFO("VulkanRenderer") << "Shadow maps: the sun's " << shadowSizes.sun << ", point lamps' " << shadowSizes.point
                                                  << ", spot lamps' " << shadowSizes.spot << " (" << mib << " MiB).";
        }
    }
    m_launchShadowSizes = shadowSizes;
    m_shadowBudget = ShadowSettings::ClampBudget(shadowBudget);
    if (!(m_shadowBudget == ShadowCasterBudget{})) {
        SUPERSONIC_LOG_INFO("VulkanRenderer") << "Shadow casters: " << m_shadowBudget.point << " point lamp(s) and " << m_shadowBudget.spot
                                              << " spot lamp(s), of " << ShadowSettings::kPointCasters << " and " << ShadowSettings::kSpotCasters << " ("
                                              << ShadowSettings::MemoryBytes(shadowSizes, m_shadowBudget) / (1024 * 1024) << " MiB of shadow maps).";
    }
    // The sizes as they will be reported (a map stated as 0 is made at its class's own fallback), and the lamps' maps made for the budget: one of each kind of lamp that may
    // cast, or a minimum-size placeholder where none may (ShadowSettings::MapCount and MapSide).
    m_shadowSizes = ShadowMapSizes{shadowSizes.sun != 0 ? shadowSizes.sun : 1024u, shadowSizes.point != 0 ? shadowSizes.point : 512u,
                                   shadowSizes.spot != 0 ? shadowSizes.spot : 1024u};
    m_shadowRoom = m_shadowBudget;
    m_shadowMap = std::make_unique<ShadowMap>(m_deviceRef, m_shadowSizes.sun);
    m_pointShadowMap = std::make_unique<PointShadowMap>(m_deviceRef, ShadowSettings::MapSide(m_shadowSizes.point, m_shadowRoom.point),
                                                        ShadowSettings::MapCount(m_shadowRoom.point));
    m_spotShadowMap = std::make_unique<ShadowMap>(m_deviceRef, ShadowSettings::MapSide(m_shadowSizes.spot, m_shadowRoom.spot),
                                                  ShadowSettings::MapCount(m_shadowRoom.spot), "Shadow spot maps");

    // Before the descriptor sets, because they bind it. It starts as a black
    // cube the shader is told to ignore, so a scene that names no environment
    // is unaffected by any of this.
    for (auto& environment : m_environments) {
        environment = std::make_unique<EnvironmentProbe>(m_deviceRef, m_commandPool);
    }

    createUniformBuffers();
    createDescriptorPool();

    initImGui();

    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Renderer initialized (pipeline pending offscreen render pass)." << std::endl;
}

ShadowMapSizes VulkanRenderer::GetShadowMapSizes() const {
    return m_shadowSizes;
}

VulkanRenderer::ShadowImageShape VulkanRenderer::GetShadowImageShape() const {
    return ShadowImageShape{m_pointShadowMap->CasterCount(), m_pointShadowMap->GetResolution(), m_spotShadowMap->GetLayerCount(), m_spotShadowMap->GetResolution(),
                            static_cast<uint32_t>(m_pointShadowMap->GetDescriptorInfos().size()), m_shadowMap->GetResolution()};
}

bool VulkanRenderer::ApplyShadowResolution(const ShadowMapSizes& sizes) {
    return replaceShadowMaps(sizes, m_shadowBudget);
}

bool VulkanRenderer::ApplyShadowCasterBudget(const ShadowCasterBudget& budget) {
    return replaceShadowMaps(m_shadowSizes, budget);
}

bool VulkanRenderer::replaceShadowMaps(const ShadowMapSizes& askedSizes, const ShadowCasterBudget& askedBudget) {
    const ShadowMapSizes sizes{ShadowSettings::ClampMapSize(askedSizes.sun), ShadowSettings::ClampMapSize(askedSizes.point), ShadowSettings::ClampMapSize(askedSizes.spot)};
    const ShadowCasterBudget budget = ShadowSettings::ClampBudget(askedBudget);

    // A map is made again when its size changes, or when more of its lamps may cast than it has room for. A budget lowered keeps the maps: the room is only as large as the most that
    // was ever asked of it, or what the last new size was made for.
    const bool sunAgain = sizes.sun != m_shadowSizes.sun;
    const bool pointAgain = sizes.point != m_shadowSizes.point || budget.point > m_shadowRoom.point;
    const bool spotAgain = sizes.spot != m_shadowSizes.spot || budget.spot > m_shadowRoom.spot;
    if (!sunAgain && !pointAgain && !spotAgain) {
        m_shadowBudget = budget;
        return true;
    }

    const ShadowCasterBudget room{pointAgain ? budget.point : m_shadowRoom.point, spotAgain ? budget.spot : m_shadowRoom.spot};
    try {
        // All of them made before any is swapped in, so that a failure changes nothing; only those that change, so that the peak is no more than it has to be.
        std::optional<ShadowMap::Images> sun;
        std::optional<PointShadowMap::Images> point;
        std::optional<ShadowMap::Images> spot;
        if (sunAgain) sun = m_shadowMap->Build(sizes.sun, kShadowCascadeCount);
        if (std::exchange(m_failNextShadowRebuild, false)) throw std::runtime_error("a test asked this replacement to fail");
        if (pointAgain) point = m_pointShadowMap->Build(ShadowSettings::MapSide(sizes.point, room.point), ShadowSettings::MapCount(room.point));
        if (spotAgain) spot = m_spotShadowMap->Build(ShadowSettings::MapSide(sizes.spot, room.spot), ShadowSettings::MapCount(room.spot));

        // Frames in flight sample the old images through the sets about to be written.
        { Profiler::DrainScope drain; m_deviceRef.GetDevice().waitIdle(); }
        if (sun) m_shadowMap->Adopt(std::move(*sun));
        if (point) m_pointShadowMap->Adopt(std::move(*point));
        if (spot) m_spotShadowMap->Adopt(std::move(*spot));
    } catch (const std::exception& error) {
        SUPERSONIC_LOG_ERROR("VulkanRenderer") << "The shadow maps could not be replaced (the sun's " << sizes.sun << ", point lamps' " << sizes.point << ", spot lamps' "
                                               << sizes.spot << "): " << error.what() << ". The old ones are kept." << std::endl;
        return false;
    }

    m_shadowSizes = sizes;
    m_shadowBudget = budget;
    m_shadowRoom = room;
    writeShadowDescriptors();
    // The new images are in no layout until a pass has drawn them, whatever the cache remembers: a lamp's pass does not know the map's size, so nothing else would tell it.
    m_shadowCache.Invalidate();
    ++m_shadowRebuilds;
    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Shadow maps replaced: the sun's " << sizes.sun << ", point lamps' " << sizes.point << ", spot lamps' " << sizes.spot << " ("
                                          << ShadowSettings::MemoryBytes(sizes, room) / (1024 * 1024) << " MiB)." << std::endl;
    return true;
}

void VulkanRenderer::ApplyShadowQuality(ShadowQualityControl& control) {
    // Everything asked for since the last frame, in one replacement. A size of 0 is the launch's; no request leaves what there is.
    ShadowCasterBudget budget = m_shadowBudget;
    bool asked = control.TakeBudgetRequest(&budget);
    ShadowMapSizes sizes = m_shadowSizes;
    uint32_t sun = 0;
    uint32_t lamps = 0;
    if (control.TakeRequest(&sun, &lamps)) {
        sizes = ShadowMapSizes{sun != 0 ? sun : m_launchShadowSizes.sun, lamps != 0 ? lamps : m_launchShadowSizes.point,
                               lamps != 0 ? lamps : m_launchShadowSizes.spot};
        asked = true;
    }
    if (asked) replaceShadowMaps(sizes, budget);
    m_shadowDistanceCap = control.DistanceCap();
    control.Publish(GetShadowMapSizes());
    control.PublishBudget(m_shadowBudget);
}

uint32_t VulkanRenderer::GetBiasedPipelineCount() const {
    return m_biasedPipelines ? m_biasedPipelines->Built() : 0u;
}

vk::PipelineCache VulkanRenderer::GetPipelineCache() const {
    return m_pipelineCache ? m_pipelineCache->Get() : nullptr;
}

void VulkanRenderer::SetOffscreenRenderPass(vk::RenderPass pass, vk::SampleCountFlagBits samples) {
    // The scene pipeline is built against the offscreen render pass, which the
    // editor owns. It is supplied once the editor has created its target - and
    // with its sample count, because a pipeline whose rasterizationSamples does
    // not match its render pass is invalid, not merely lower quality.
    m_offscreenRenderPass = pass;
    m_offscreenSamples = samples;
    createGraphicsPipeline();

    // The texture registry allocates against the pipeline's material set layout,
    // so it cannot exist until the pipeline does.
    m_renderTextures.reset();   // its ids are the old registry's
    m_textureRegistry = std::make_unique<TextureRegistry>(
        m_deviceRef, m_commandPool, m_pipeline->GetMaterialSetLayout());
    m_renderTextures = std::make_unique<RenderTextureTargets>(m_deviceRef, *m_textureRegistry, *m_uiImages);

    createDescriptorSets();
}

VulkanRenderer::~VulkanRenderer() {
    // A bake still running on a worker stops at its next row: it holds no pointer to this renderer, but quitting would otherwise wait it out when the job
    // system shuts down.
    if (m_environmentJob) m_environmentJob->cancel->store(true);

    vk::Device device = m_deviceRef.GetDevice();

    // Whatever is still queued for deferred destruction runs NOW, before the
    // ImGui backend goes: a UI image's deleter gives its descriptor set back
    // through ImGui_ImplVulkan_RemoveTexture, which reads the backend's data
    // and has none to read once Shutdown has run. Safe here because the app
    // waits the device idle before it destroys the renderer, and idempotent
    // if it did not: the wait is repeated. The flush after cleanupSwapchain
    // below stays, for anything queued by the teardown itself.
    //
    // The wait is caught, for the reason SupersonicApp's destructor gives: a
    // device that was lost makes waitIdle throw, and a throw out of a
    // destructor during unwinding is std::terminate before the message about
    // the loss is shown. A lost device runs nothing, so the flush is safe
    // either way.
    try {
        device.waitIdle();
    } catch (const vk::SystemError& error) {
        SUPERSONIC_LOG_WARN("VulkanRenderer")
            << "waitIdle failed during shutdown (" << error.what() << "); tearing down anyway.";
    }
    // The render textures' targets give their ImGui descriptors back through the flush below, while the backend is there to take them.
    m_renderTextures.reset();
    m_deviceRef.FlushDeferredDestroys();

    // The device is idle, so no frame is still writing a timestamp pool.
    m_gpuTimer.reset();

    ImGui_ImplVulkan_Shutdown();
#if SUPERSONIC_WINDOW_GLFW
    ImGui_ImplGlfw_Shutdown();
#endif
    ImGui::DestroyContext();

    if (m_imguiPool) {
        device.destroyDescriptorPool(m_imguiPool);
        m_imguiPool = nullptr;
    }

    if (m_descriptorPool) {
        device.destroyDescriptorPool(m_descriptorPool);
        m_descriptorPool = nullptr;
    }
    if (m_overlayPool) {
        device.destroyDescriptorPool(m_overlayPool);
        m_overlayPool = nullptr;
    }
    m_overlayViews = {};

    m_textureRegistry.reset();
    m_uniformBuffers.clear();
    m_jointPaletteBuffers.clear();
    m_uvTransformBuffers.clear();
    m_instanceBuffers.clear();
    m_lightBuffers.clear();
    m_clusterRangeBuffers.clear();
    m_lightIndexBuffers.clear();
    m_light2DBuffers.clear();
    m_shadow2DBuffers.clear();
    m_captureBuffer.reset();
    m_meshRegistry.reset();
    m_screenOverlayPipeline.reset();
    if (m_screenOverlayRenderPass) {
        device.destroyRenderPass(m_screenOverlayRenderPass);
        m_screenOverlayRenderPass = nullptr;
    }
    destroyWindowOverlay();
    m_shadowPipeline.reset();
    m_shadowCutoutPipeline.reset();
    m_depthPrepassPipeline.reset();
    m_depthPrepass.reset();
    m_shadowMap.reset();

    destroySyncObjects();

    if (m_commandPool) {
        device.destroyCommandPool(m_commandPool);
        m_commandPool = nullptr;
    }

    cleanupSwapchain();

    // Anything still queued for deferred destruction, now that the device has
    // been waited idle. Leaving these would leak - and worse, they hold lambdas
    // capturing registries that are about to be destroyed.
    m_deviceRef.FlushDeferredDestroys();

    // After the pipelines, so anything compiled during this run is in the blob
    // that gets written out.
    m_pipelineCache.reset();

    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Subsystem resources destroyed cleanly." << std::endl;
}

void VulkanRenderer::destroySyncObjects() {
    vk::Device device = m_deviceRef.GetDevice();

    for (auto& fence : m_inFlightFences) {
        if (fence) device.destroyFence(fence);
    }
    for (auto& semaphore : m_renderFinishedSemaphores) {
        if (semaphore) device.destroySemaphore(semaphore);
    }
    for (auto& semaphore : m_imageAvailableSemaphores) {
        if (semaphore) device.destroySemaphore(semaphore);
    }

    m_inFlightFences.clear();
    m_renderFinishedSemaphores.clear();
    m_imageAvailableSemaphores.clear();
}

void VulkanRenderer::cleanupSwapchain() {
    vk::Device device = m_deviceRef.GetDevice();

    for (auto framebuffer : m_framebuffers) {
        if (framebuffer) {
            device.destroyFramebuffer(framebuffer);
        }
    }
    m_framebuffers.clear();

    if (m_renderPass) {
        device.destroyRenderPass(m_renderPass);
        m_renderPass = nullptr;
    }
}

void VulkanRenderer::RecreateSwapchain() {
    int width = 0, height = 0;
#if SUPERSONIC_WINDOW_GLFW
    glfwGetFramebufferSize(m_windowRef.GetNativeWindow(), &width, &height);
    while ((width == 0 || height == 0) && !glfwWindowShouldClose(m_windowRef.GetNativeWindow())) {
        glfwGetFramebufferSize(m_windowRef.GetNativeWindow(), &width, &height);
        glfwWaitEvents();
    }
    // Asked to close while minimised - the taskbar's Close on a minimised window - the
    // wait above used to go on until somebody restored it, so the window could not be
    // closed. Nothing to build on: leave the old swapchain for the shutdown that is
    // coming, as the no-window branch below does.
    if (width == 0 || height == 0) return;
#else
    // Not a wait here: with no window there is nothing to build on, and the
    // app waits for one in Window::PollEvents, after which RestoreSurface
    // builds everything this would.
    m_windowRef.GetFramebufferSize(width, height);
    if (width == 0 || height == 0 || !m_deviceRef.GetSurface()) return;
#endif

    { Profiler::DrainScope drain; m_deviceRef.GetDevice().waitIdle(); }
    cleanupSwapchain();

    m_swapchainRef.Recreate(m_windowRef);
    createRenderPass();
    createFramebuffers();

    // The window overlay's pipeline was built against a pass of the old
    // swapchain's format; a new swapchain need not have it (a surface given back
    // by the platform is chosen afresh). The device is idle, so the old ones go.
    if (m_overlayPlacement != ScreenOverlay::Placement::Picture &&
        (m_swapchainRef.GetImageFormat() != m_windowOverlayFormat ||
         m_swapchainRef.IsReadable() != m_windowOverlayReadable)) {
        destroyWindowOverlay();
        buildWindowOverlay();
    }

    // The swapchain image count can change, and renderFinished semaphores are
    // sized per image, so the sync objects have to be rebuilt with it.
    destroySyncObjects();
    createSyncObjects();

    m_windowRef.ResetResizedFlag();
    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Swapchain recreated for window size (" << width << "x" << height << ")." << std::endl;
}

#if !SUPERSONIC_WINDOW_GLFW
void VulkanRenderer::ReleaseSurface() {
    // Called while the platform takes the window away (APP_CMD_TERM_WINDOW, in the middle of the event
    // pump): a throw out of it would leave the glue half way through a command.
    try {
        m_deviceRef.GetDevice().waitIdle();
    } catch (const std::exception& error) {
        SUPERSONIC_LOG_ERROR("VulkanRenderer") << "Waiting for the GPU to idle failed as the surface was released: "
                                               << error.what();
    }
    cleanupSwapchain();
    m_swapchainRef.Cleanup();
    m_deviceRef.DestroySurface();
}

void VulkanRenderer::RestoreSurface() {
    m_deviceRef.RecreateSurface(m_windowRef);
    RecreateSwapchain();
}

bool VulkanRenderer::HasSurface() const {
    return m_deviceRef.GetSurface() && m_swapchainRef.GetSwapChain();
}
#endif

namespace {

// The swapchain's pass: one colour attachment in the swapchain's format, cleared, drawn and presented. Also built, and
// never begun, for the window overlay's pipeline (buildWindowOverlay), which must be built against a pass COMPATIBLE with
// this one: made by this same function from the same format and readability, it is identical, which is compatible under
// the strictest reading of the rules.
vk::RenderPass makeSwapchainRenderPass(vk::Device device, vk::Format format, bool readable) {
    vk::AttachmentDescription colorAttachment{};
    colorAttachment.format = format;
    colorAttachment.samples = vk::SampleCountFlagBits::e1;
    colorAttachment.loadOp = vk::AttachmentLoadOp::eClear;
    colorAttachment.storeOp = vk::AttachmentStoreOp::eStore;
    colorAttachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    colorAttachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    colorAttachment.initialLayout = vk::ImageLayout::eUndefined;
    colorAttachment.finalLayout = vk::ImageLayout::ePresentSrcKHR;

    vk::AttachmentReference colorAttachmentRef{};
    colorAttachmentRef.attachment = 0;
    colorAttachmentRef.layout = vk::ImageLayout::eColorAttachmentOptimal;

    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentRef;

    vk::SubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    dependency.srcAccessMask = vk::AccessFlagBits::eNone;
    dependency.dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    dependency.dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite;

    // A readable swapchain's frame may be copied after the pass
    // (recordSwapchainCapture). The implicit dependency out of a pass ends at
    // BOTTOM_OF_PIPE, which nothing can chain from, so without this one the
    // copy's barrier would not be ordered after the attachment writes and the
    // transition to PresentSrc. Added only then, so any other swapchain's pass
    // is exactly what it was.
    vk::SubpassDependency toCopy{};
    toCopy.srcSubpass = 0;
    toCopy.dstSubpass = VK_SUBPASS_EXTERNAL;
    toCopy.srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    toCopy.srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite;
    toCopy.dstStageMask = vk::PipelineStageFlagBits::eTransfer;
    toCopy.dstAccessMask = vk::AccessFlagBits::eTransferRead;
    const std::array<vk::SubpassDependency, 2> dependencies{dependency, toCopy};

    vk::RenderPassCreateInfo renderPassInfo{};
    renderPassInfo.attachmentCount = 1;
    renderPassInfo.pAttachments = &colorAttachment;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = readable ? 2u : 1u;
    renderPassInfo.pDependencies = dependencies.data();

    return device.createRenderPass(renderPassInfo);
}

} // namespace

void VulkanRenderer::createRenderPass() {
    m_renderPass = makeSwapchainRenderPass(m_deviceRef.GetDevice(), m_swapchainRef.GetImageFormat(),
                                           m_swapchainRef.IsReadable());
    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Swapchain RenderPass (ImGui UI Pass) created." << std::endl;
}

void VulkanRenderer::createFramebuffers() {
    const auto& imageViews = m_swapchainRef.GetImageViews();
    m_framebuffers.resize(imageViews.size());

    for (size_t i = 0; i < imageViews.size(); i++) {
        vk::ImageView attachments[] = { imageViews[i] };

        vk::FramebufferCreateInfo framebufferInfo{};
        framebufferInfo.renderPass = m_renderPass;
        framebufferInfo.attachmentCount = 1;
        framebufferInfo.pAttachments = attachments;
        framebufferInfo.width = m_swapchainRef.GetExtent().width;
        framebufferInfo.height = m_swapchainRef.GetExtent().height;
        framebufferInfo.layers = 1;

        m_framebuffers[i] = m_deviceRef.GetDevice().createFramebuffer(framebufferInfo);
    }

    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Created " << m_framebuffers.size() << " Swapchain Framebuffers." << std::endl;
}

void VulkanRenderer::createCommandPool() {
    QueueFamilyIndices queueFamilyIndices = m_deviceRef.FindQueueFamilies();

    vk::CommandPoolCreateInfo poolInfo{};
    poolInfo.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    poolInfo.queueFamilyIndex = queueFamilyIndices.graphicsFamily.value();

    m_commandPool = m_deviceRef.GetDevice().createCommandPool(poolInfo);
    SUPERSONIC_LOG_INFO("VulkanRenderer") << "CommandPool created successfully." << std::endl;
}

void VulkanRenderer::createCommandBuffers() {
    vk::CommandBufferAllocateInfo allocInfo{};
    allocInfo.commandPool = m_commandPool;
    allocInfo.level = vk::CommandBufferLevel::ePrimary;
    allocInfo.commandBufferCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT);

    m_commandBuffers = m_deviceRef.GetDevice().allocateCommandBuffers(allocInfo);
    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Allocated " << m_commandBuffers.size() << " CommandBuffers." << std::endl;
}

void VulkanRenderer::createSyncObjects() {
    const size_t imageCount = m_swapchainRef.GetImageViews().size();

    m_imageAvailableSemaphores.resize(MAX_FRAMES_IN_FLIGHT);
    m_inFlightFences.resize(MAX_FRAMES_IN_FLIGHT);

    // One renderFinished semaphore per swapchain image. With only
    // MAX_FRAMES_IN_FLIGHT of them, a submit could re-signal a semaphore whose
    // present wait had not been consumed yet on a 3-image swapchain.
    m_renderFinishedSemaphores.resize(imageCount);

    // Which frame last drew into each swapchain image: nothing yet, and the fences below are new.
    m_imageFrames.Reset(imageCount);

    vk::SemaphoreCreateInfo semaphoreInfo{};
    vk::FenceCreateInfo fenceInfo{};
    fenceInfo.flags = vk::FenceCreateFlagBits::eSignaled;

    vk::Device device = m_deviceRef.GetDevice();
    for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        m_imageAvailableSemaphores[i] = device.createSemaphore(semaphoreInfo);
        m_inFlightFences[i] = device.createFence(fenceInfo);
    }
    for (size_t i = 0; i < imageCount; i++) {
        m_renderFinishedSemaphores[i] = device.createSemaphore(semaphoreInfo);
    }

    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Sync primitives created ("
              << MAX_FRAMES_IN_FLIGHT << " frames in flight, " << imageCount << " images)." << std::endl;
}

bool VulkanRenderer::takeSceneDepthRequest(entt::registry& registry) {
    bool wanted = std::exchange(m_sceneDepthRequested, false);
    if (SceneDepthControl* const* control = registry.ctx().find<SceneDepthControl*>(); control != nullptr && *control != nullptr) {
        wanted = (*control)->Take() || wanted;
    }
    return wanted;
}

void VulkanRenderer::prepareSceneDepth(bool wanted, uint32_t width, uint32_t height) {
    if (wanted && m_depthPrepass->NeedsImage(width, height)) {
        // The frame before this one may still be reading the old image.
        if (m_depthPrepass->HasImage()) {
            Profiler::DrainScope drain;
            m_deviceRef.GetDevice().waitIdle();
        }
        m_depthPrepass->Build(width, height);
    }
    // Zero for the stand-in, else the count of the image built: a view's handle may be recycled, its count is not.
    const uint64_t read = wanted ? m_depthPrepass->Generation() : 0;
    if (m_sceneDepthBound[m_currentFrame] != read) {
        writeSceneDepthBinding(m_currentFrame, wanted ? m_depthPrepass->GetImageView() : m_depthPrepass->GetStandInView(), read);
    }
    m_sceneDepthExtent = m_sceneDepthBound[m_currentFrame] == 0 ? vk::Extent2D{1, 1}
                                                                : vk::Extent2D{m_depthPrepass->Width(), m_depthPrepass->Height()};
}

// The write and the record of it are one step, so a caller cannot keep the record and lose the write.
void VulkanRenderer::writeSceneDepthBinding(uint32_t frame, vk::ImageView view, uint64_t generation) {
    vk::DescriptorImageInfo image{};
    image.imageView = view;
    image.imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    vk::WriteDescriptorSet write{};
    write.dstSet = m_descriptorSets[frame];
    write.dstBinding = VulkanPipeline::kSceneDepthBinding;
    write.descriptorCount = 1;
    write.descriptorType = vk::DescriptorType::eSampledImage;
    write.pImageInfo = &image;
    m_deviceRef.GetDevice().updateDescriptorSets(1, &write, 0, nullptr);
    m_sceneDepthBound[frame] = generation;
}

void VulkanRenderer::recordDepthPrepass(vk::CommandBuffer commandBuffer, entt::registry& registry, const Frustum& cameraFrustum,
                                        const glm::mat4& viewProj, uint32_t layerMask) {
    const uint32_t width = m_depthPrepass->Width();
    const uint32_t height = m_depthPrepass->Height();
    RenderSystem::GatherDepthPrepassDraws(registry, *m_meshRegistry, m_prepassDraws, layerMask);

    vk::ClearValue farPlane{};
    farPlane.depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
    vk::RenderPassBeginInfo pass{};
    pass.renderPass = m_depthPrepass->GetRenderPass();
    pass.framebuffer = m_depthPrepass->GetFramebuffer();
    pass.renderArea.extent = vk::Extent2D{width, height};
    pass.clearValueCount = 1;
    pass.pClearValues = &farPlane;

    {
        DebugLabels::Scope label(m_labels, commandBuffer, "Depth prepass");
        commandBuffer.beginRenderPass(pass, vk::SubpassContents::eInline);
        const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
        const vk::Rect2D scissor{{0, 0}, pass.renderArea.extent};
        commandBuffer.setViewport(0, 1, &viewport);
        commandBuffer.setScissor(0, 1, &scissor);
        RenderSystem::RenderDepthPrepass(m_prepassDraws, *m_depthPrepassPipeline, commandBuffer, m_descriptorSets[m_currentFrame],
                                         viewProj, cameraFrustum, m_renderStats);
        commandBuffer.endRenderPass();
    }
    DepthPrepass::RecordToShaderRead(commandBuffer, m_depthPrepass->GetImage());
    if (m_afterSceneDepthForTest) {
        m_afterSceneDepthForTest(commandBuffer, m_depthPrepass->GetImage(), width, height);
    }
}

void VulkanRenderer::createGraphicsPipeline() {
    if (!m_offscreenRenderPass) {
        throw std::runtime_error("Offscreen render pass must be set before creating the scene pipeline!");
    }

    // One cache backs all three pipelines and outlives the process, so a
    // swapchain recreation - which rebuilds every pipeline - costs a lookup
    // rather than three shader compiles.
    if (!m_pipelineCache) {
        m_pipelineCache = std::make_unique<PipelineCache>(m_deviceRef, m_pipelineCachePath);
    }

    // The compact scene set of a GPU that allows few storage buffers (renderer/SceneLimits.hpp): every pipeline that
    // binds the scene set is built with it, the scene pipelines from the shader without the lit surface, and no sky.
    const bool compact = m_deviceRef.UsesCompactSceneSet();
    const char* const sceneFragment = compact ? "assets/shaders/frag_compact.spv" : "assets/shaders/frag.spv";

    VulkanPipeline::Options sceneOptions{};
    sceneOptions.cache = m_pipelineCache->Get();
    sceneOptions.samples = m_offscreenSamples;
    sceneOptions.spritesOnly = m_spritesOnlyScene || compact;
    sceneOptions.compactSceneSet = compact;

    m_pipeline = std::make_unique<VulkanPipeline>(
        m_deviceRef.GetDevice(),
        m_offscreenRenderPass,
        "assets/shaders/vert.spv",
        sceneFragment,
        sceneOptions);
    requireDeviceSceneSet(*m_pipeline, "scene");
    pumpStartup();

    // The same shaders, blended, for anything a material marks transparent.
    //
    // depthWrite off: a transparent surface must not occlude what is behind it,
    // which is the whole reason the pass is separate. Depth TEST stays on, so
    // opaque geometry still hides it.
    //
    // cullMode none, because a transparent surface is usually one someone
    // expects to see from both sides - a window, a sheet of water, a decal.
    VulkanPipeline::Options blendOptions = sceneOptions;
    blendOptions.blendEnable = true;
    blendOptions.depthWrite = false;
    blendOptions.cullMode = vk::CullModeFlagBits::eNone;

    m_transparentPipeline = std::make_unique<VulkanPipeline>(
        m_deviceRef.GetDevice(),
        m_offscreenRenderPass,
        "assets/shaders/vert.spv",
        sceneFragment,
        blendOptions);
    requireDeviceSceneSet(*m_transparentPipeline, "transparent");
    pumpStartup();

    // The blended pipeline once more, adding instead of mixing. Everything else
    // - no depth write, both faces - holds for a glow for the same reasons.
    VulkanPipeline::Options additiveOptions = blendOptions;
    additiveOptions.blendEquation = BlendEquation::Add;

    m_additivePipeline = std::make_unique<VulkanPipeline>(
        m_deviceRef.GetDevice(),
        m_offscreenRenderPass,
        "assets/shaders/vert.spv",
        sceneFragment,
        additiveOptions);
    requireDeviceSceneSet(*m_additivePipeline, "additive");
    pumpStartup();

    // And once more for a colour the shader has already multiplied by its
    // alpha (MaterialComponent::BlendMode::Premultiplied): One,
    // OneMinusSrcAlpha. Built whether or not a scene asks for it, like the
    // additive one - a pipeline is created with the swapchain, not per frame.
    VulkanPipeline::Options premultipliedOptions = blendOptions;
    premultipliedOptions.blendEquation = BlendEquation::Premultiplied;

    m_premultipliedPipeline = std::make_unique<VulkanPipeline>(
        m_deviceRef.GetDevice(),
        m_offscreenRenderPass,
        "assets/shaders/vert.spv",
        sceneFragment,
        premultipliedOptions);
    requireDeviceSceneSet(*m_premultipliedPipeline, "premultiplied");
    pumpStartup();

    // The depth-biased variants of the three, for a material's groundBias (HK10): built when a draw first asks for one, so
    // that a game that never does - both live ones - pays for none at startup. Replaced here with the others, which the
    // caller has waited for the device before rebuilding.
    m_biasedPipelines = std::make_unique<BiasedPipelines>([this, blendOptions, sceneFragment](BlendEquation equation) {
        auto biased = std::make_unique<VulkanPipeline>(m_deviceRef.GetDevice(), m_offscreenRenderPass,
                                                       "assets/shaders/vert.spv", sceneFragment,
                                                       GroundBiasedOptions(blendOptions, equation));
        requireDeviceSceneSet(*biased, "biased blended");
        SUPERSONIC_LOG_INFO("VulkanRenderer") << "Depth-biased blended pipeline built (ground bias)." << std::endl;
        return biased;
    });

    // A game's own surface shaders (HK9): the stock vertex shader and the stock pass's state with the game's fragment shader, for
    // whichever of the states above a material asks. Not under the compact set, whose layout none is written for.
    const SurfaceShaders::Make makeSurface = [this, sceneOptions, blendOptions](const std::string& path,
                                                                                const SurfaceVariant& variant) {
        VulkanPipeline::Options options = sceneOptions;
        if (variant.blended) {
            options = variant.biased ? GroundBiasedOptions(blendOptions, variant.equation) : blendOptions;
            options.blendEquation = variant.equation;
        }
        auto surface = std::make_unique<VulkanPipeline>(m_deviceRef.GetDevice(), m_offscreenRenderPass,
                                                        "assets/shaders/vert.spv", path, options);
        requireDeviceSceneSet(*surface, "surface");
        SUPERSONIC_LOG_INFO("VulkanRenderer") << "Surface shader pipeline built: " << path
                                              << (variant.blended ? " (blended)." : " (opaque).") << std::endl;
        return surface;
    };
    if (m_surfaceShaders) {
        m_surfaceShaders->Rebuild(makeSurface);
    } else {
        m_surfaceShaders = std::make_unique<SurfaceShaders>(makeSurface, !compact);
    }

    // Sky. No vertex input - the triangle comes from gl_VertexIndex - and no
    // depth write, because nothing is ever behind it. The depth TEST stays on:
    // it is drawn at z = 1.0 with the existing lessOrEqual compare, so it fills
    // only the pixels opaque geometry did not claim. Drawing it first instead
    // would shade every pixel the scene then covers.
    VulkanPipeline::Options skyOptions{};
    skyOptions.cache = m_pipelineCache->Get();
    skyOptions.samples = m_offscreenSamples;
    skyOptions.useVertexInput = false;
    skyOptions.depthWrite = false;
    skyOptions.cullMode = vk::CullModeFlagBits::eNone;

    // None under the compact set: sky.frag reads the first light, a binding that set leaves out.
    m_skyPipeline.reset();
    if (!compact) {
        m_skyPipeline = std::make_unique<VulkanPipeline>(
            m_deviceRef.GetDevice(),
            m_offscreenRenderPass,
            "assets/shaders/sky_vert.spv",
            "assets/shaders/sky_frag.spv",
            skyOptions);
        requireDeviceSceneSet(*m_skyPipeline, "sky");
        pumpStartup();
    }

    // Infinite ground grid: a full-screen triangle pair with no vertex input,
    // alpha blended, writing depth so scene geometry occludes it.
    VulkanPipeline::Options gridOptions{};
    gridOptions.blendEnable = true;
    gridOptions.depthWrite = false;
    gridOptions.cullMode = vk::CullModeFlagBits::eNone;
    gridOptions.useVertexInput = false;
    gridOptions.cache = m_pipelineCache->Get();
    gridOptions.samples = m_offscreenSamples;
    gridOptions.compactSceneSet = compact;

    m_gridPipeline = std::make_unique<VulkanPipeline>(
        m_deviceRef.GetDevice(),
        m_offscreenRenderPass,
        "assets/shaders/grid_vert.spv",
        "assets/shaders/grid_frag.spv",
        gridOptions);
    requireDeviceSceneSet(*m_gridPipeline, "grid");
    pumpStartup();

    // Depth-only pass from the light. No colour attachment, and depth bias to
    // stop surfaces shadowing themselves.
    VulkanPipeline::Options shadowOptions{};
    shadowOptions.compactSceneSet = compact;
    shadowOptions.colorAttachmentCount = 0;
    shadowOptions.depthBias = true;
    // Front-face culling during the depth pass pushes acne to back faces, which
    // the camera cannot see.
    shadowOptions.cullMode = vk::CullModeFlagBits::eFront;
    shadowOptions.cache = m_pipelineCache->Get();
    // The depth pass takes the cascade's transform in the push constant instead
    // of reading the scene UBO, so its range is a different size.
    shadowOptions.pushConstantSize = static_cast<uint32_t>(sizeof(ShadowPushConstantData));
    // Both stages, and on BOTH depth pipelines even though shadow.frag reads
    // nothing. vkCmdPushConstants requires the record-time mask to name every
    // stage the range declares, so one mask for both pipelines means one push
    // call in RenderDepthOnly rather than a mask that has to track which
    // pipeline is bound - and a range that declares a stage its shader ignores
    // is legal, while the two disagreeing is a validation error on every
    // shadow draw. It also keeps the two layouts identically defined, so
    // switching pipelines mid-pass does not disturb the bound scene set.
    shadowOptions.pushConstantStages =
        vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    // Retuned down. These constants were set against a fixed ~80-unit ortho
    // range; a cascade's depth range now spans the whole scene along the light
    // axis and can be several times that, which turns the same constants into
    // several times the world-space offset and visibly detaches contact
    // shadows. The shader's per-cascade normal offset does the work now.
    shadowOptions.depthBiasConstant = 0.6f;
    shadowOptions.depthBiasSlope = 1.1f;

    m_shadowPipeline = std::make_unique<VulkanPipeline>(
        m_deviceRef.GetDevice(),
        m_shadowMap->GetRenderPass(),
        "assets/shaders/shadow_vert.spv",
        "assets/shaders/shadow_frag.spv",
        shadowOptions);
    requireDeviceSceneSet(*m_shadowPipeline, "shadow");
    pumpStartup();

    // The same pass for surfaces that are mostly holes, differing in the two
    // things a cut-out caster actually needs.
    VulkanPipeline::Options cutoutOptions = shadowOptions;

    // BOTH faces. Front-face culling is a good trade for a crate and a wrong
    // one for a card: the cube's -Y face carries the +Y face's texture
    // coordinates flipped in v (see ModelLoader::GenerateCube), so culling the
    // face the light actually strikes leaves the far one casting, and the shape
    // cast is the MIRROR of the shape drawn. That is worse than the solid
    // rectangle it replaces, because it looks like it works. A single-sided
    // quad lit from its front is not in the depth pass at all under eFront.
    //
    // The acne this used to buy is the normal offset's job now - the same
    // reason the bias constants above were retuned down - and it is only spent
    // on the handful of casters that opt in by having a cutoff.
    cutoutOptions.cullMode = vk::CullModeFlagBits::eNone;

    m_shadowCutoutPipeline = std::make_unique<VulkanPipeline>(
        m_deviceRef.GetDevice(),
        m_shadowMap->GetRenderPass(),
        "assets/shaders/shadow_vert.spv",
        "assets/shaders/shadow_cutout_frag.spv",
        cutoutOptions);
    requireDeviceSceneSet(*m_shadowCutoutPipeline, "shadow cutout");
    pumpStartup();

    // The depth prepass (HK6 stage B): the shadow pass's shaders from the camera, so no shader of its own. It culls the back faces, as the scene pass
    // does (the shadow pass culls the front ones), and has no depth bias: what it writes is compared with the camera's depth, not the light's.
    if (!m_depthPrepass) m_depthPrepass = std::make_unique<DepthPrepass>(m_deviceRef, m_commandPool);
    VulkanPipeline::Options prepassOptions = shadowOptions;
    prepassOptions.cullMode = vk::CullModeFlagBits::eBack;
    prepassOptions.depthBias = false;
    m_depthPrepassPipeline = std::make_unique<VulkanPipeline>(
        m_deviceRef.GetDevice(),
        m_depthPrepass->GetRenderPass(),
        "assets/shaders/shadow_vert.spv",
        "assets/shaders/shadow_frag.spv",
        prepassOptions);
    requireDeviceSceneSet(*m_depthPrepassPipeline, "depth prepass");
    pumpStartup();

    // Persist whatever the driver just compiled, so the next launch starts warm.
    m_pipelineCache->Save();

    // World-space shapes (core/WorldShapes.hpp): line lists drawn in the scene pass, blended, depth-WRITING nothing - the
    // list that is depth-TESTED against the scene (a ground decal goes behind the wall in front of it) and the OVERLAY
    // list, drawn with the test off for a line that has to show through the geometry it annotates (a collider's outline
    // inside the opaque mesh it is the shape of). Both from ONE function, WorldShapePipelineOptions, with the scene-set
    // choice the device made, so the two cannot differ in anything but the depth test and the compact scene set
    // cannot be dropped from one of them: they bind the same scene descriptor set, and a pipeline's layout includes it.
    // The same two blobs; no GLSL.
    {
        const auto buildShapePipeline = [&](const VulkanPipelineOptions& options) {
            return std::make_unique<VulkanPipeline>(
                m_deviceRef.GetDevice(),
                m_offscreenRenderPass,
                "assets/shaders/world_shape_vert.spv",
                "assets/shaders/world_shape_frag.spv",
                options);
        };
        m_worldShapePipeline = buildShapePipeline(
            WorldShapePipelineOptions(true, compact, m_offscreenSamples, m_pipelineCache->Get()));
        requireDeviceSceneSet(*m_worldShapePipeline, "world shape");
        pumpStartup();
        m_worldShapeOverlayPipeline = buildShapePipeline(
            WorldShapePipelineOptions(false, compact, m_offscreenSamples, m_pipelineCache->Get()));
        requireDeviceSceneSet(*m_worldShapeOverlayPipeline, "world shape overlay");
        pumpStartup();
    }

    // The screen overlay: no vertex input, blended, no depth, one sample - the
    // composited image it draws into has no depth buffer, no multisampling and
    // no use for a scene's vertex layout.
    {
        if (!m_screenOverlayRenderPass) {
            m_screenOverlayRenderPass = BloomPass::MakeOverlayRenderPass(m_deviceRef.GetDevice());
        }
        m_screenOverlayPipeline = std::make_unique<VulkanPipeline>(
            m_deviceRef.GetDevice(),
            m_screenOverlayRenderPass,
            "assets/shaders/screen_overlay_vert.spv",
            "assets/shaders/screen_overlay_frag.spv",
            screenOverlayOptions());
        requireDeviceSceneSet(*m_screenOverlayPipeline, "screen overlay");
        pumpStartup();
    }

    // Again, now that the shape and overlay pipelines and ImGui's are in it too (a save with nothing new in it writes nothing).
    m_pipelineCache->Save();

    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Scene, grid, shape, overlay and shadow pipelines created." << std::endl;
}

VulkanPipeline::Options VulkanRenderer::screenOverlayOptions() const {
    return ScreenOverlayPipelineOptions(m_pipelineCache ? m_pipelineCache->Get() : vk::PipelineCache{},
                                        m_deviceRef.UsesCompactSceneSet());
}

void VulkanRenderer::requireDeviceSceneSet(const VulkanPipeline& pipeline, const char* name) const {
    if (pipeline.UsesCompactSceneSet() == m_deviceRef.UsesCompactSceneSet()) return;
    throw std::logic_error(std::string("VulkanRenderer: the ") + name + " pipeline was built with the " +
                           (pipeline.UsesCompactSceneSet() ? "compact" : "full") + " scene set and the device chose the " +
                           (m_deviceRef.UsesCompactSceneSet() ? "compact" : "full") + " one");
}

void VulkanRenderer::SetScreenOverlayPlacement(ScreenOverlay::Placement placement) {
    m_overlayPlacement = placement;
    if (m_windowOverlayPipeline || m_windowOverlayRenderPass) {
        // A frame in flight may still be drawing with them.
        { Profiler::DrainScope drain; m_deviceRef.GetDevice().waitIdle(); }
        destroyWindowOverlay();
    }
    if (placement != ScreenOverlay::Placement::Picture) buildWindowOverlay();
}

void VulkanRenderer::buildWindowOverlay() {
    const vk::Format format = m_swapchainRef.GetImageFormat();
    const bool readable = m_swapchainRef.IsReadable();
    // Remembered whether or not anything is built, so RecreateSwapchain tries again only when they change.
    m_windowOverlayFormat = format;
    m_windowOverlayReadable = readable;

    // The overlay mixes display values over display values (ScreenOverlay.hpp), which is what a blend does on an 8-bit
    // UNORM image and on nothing else: an sRGB one would decode, blend in linear light and encode again, and a wider one
    // is not the bytes the picture path writes. VulkanSwapchain asks for UNORM; a surface without it keeps the old path.
    if (format != vk::Format::eB8G8R8A8Unorm && format != vk::Format::eR8G8B8A8Unorm) {
        if (!m_windowOverlayRefusalLogged) {
            m_windowOverlayRefusalLogged = true;
            SUPERSONIC_LOG_WARN("VulkanRenderer")
                << "Screen overlay: the swapchain is " << vk::to_string(format)
                << ", not 8-bit UNORM, so the overlay is drawn into the picture rather than on the window.";
        }
        return;
    }

    // Caught: this path is an opt-in a game takes for sharper text, and a driver that cannot build it must cost that
    // game its sharp text, not its start.
    try {
        m_windowOverlayRenderPass = makeSwapchainRenderPass(m_deviceRef.GetDevice(), format, readable);
        m_windowOverlayPipeline = std::make_unique<VulkanPipeline>(
            m_deviceRef.GetDevice(),
            m_windowOverlayRenderPass,
            "assets/shaders/screen_overlay_vert.spv",
            "assets/shaders/screen_overlay_frag.spv",
            screenOverlayOptions());
    } catch (const std::exception& error) {
        SUPERSONIC_LOG_ERROR("VulkanRenderer") << "Screen overlay: the window's pipeline could not be built ("
                                               << error.what() << "); the overlay is drawn into the picture.";
        destroyWindowOverlay();
        return;
    }
    // Outside the try above, on purpose: its catch logs and falls back to the picture, which would turn a pipeline built
    // with the wrong scene set into one quiet line in the log.
    requireDeviceSceneSet(*m_windowOverlayPipeline, "window overlay");
    pumpStartup();
    if (m_pipelineCache) m_pipelineCache->Save();
    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Screen overlay: can be drawn on the window (" << vk::to_string(format)
                                          << ").";
}

void VulkanRenderer::destroyWindowOverlay() {
    // Callers make sure the device is idle (or was waited idle since the last submit that used these).
    m_windowOverlayPipeline.reset();
    if (m_windowOverlayRenderPass) {
        m_deviceRef.GetDevice().destroyRenderPass(m_windowOverlayRenderPass);
        m_windowOverlayRenderPass = nullptr;
    }
}

void VulkanRenderer::createUniformBuffers() {
    const vk::DeviceSize bufferSize = sizeof(UniformBufferObject);
    m_uniformBuffers.resize(MAX_FRAMES_IN_FLIGHT);

    for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        m_uniformBuffers[i] = std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(),
            bufferSize,
            vk::BufferUsageFlagBits::eUniformBuffer,
            VMA_MEMORY_USAGE_CPU_TO_GPU,
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    }

    // One joint palette per frame in flight, persistently mapped. Sized once at
    // capacity: a storage buffer descriptor has to be valid every frame whether
    // or not the scene has anything skinned in it.
    m_jointPaletteBuffers.resize(MAX_FRAMES_IN_FLIGHT);
    const vk::DeviceSize paletteSize = static_cast<vk::DeviceSize>(sizeof(glm::mat4)) * m_paletteCapacity;
    for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        m_jointPaletteBuffers[i] = std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(),
            paletteSize,
            vk::BufferUsageFlagBits::eStorageBuffer,
            VMA_MEMORY_USAGE_CPU_TO_GPU,
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    }

    // The frame's texture coordinate transforms, one buffer per frame in
    // flight, sized at capacity like the palette above and for the same reason:
    // the descriptor has to be valid every frame, and the shader reads it on
    // every draw whether the scene scrolls anything or not.
    m_instanceBuffers.resize(MAX_FRAMES_IN_FLIGHT);
    for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        m_instanceBuffers[i] = std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(),
            sizeof(PushConstantData) * kMaxInstances,
            vk::BufferUsageFlagBits::eStorageBuffer,
            VMA_MEMORY_USAGE_CPU_TO_GPU,
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    }
    m_instanceScratch.reserve(kMaxInstances);

    m_uvTransformBuffers.resize(MAX_FRAMES_IN_FLIGHT);
    for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        m_uvTransformBuffers[i] = std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(),
            sizeof(UvTransform) * kMaxUvTransforms,
            vk::BufferUsageFlagBits::eStorageBuffer,
            VMA_MEMORY_USAGE_CPU_TO_GPU,
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    }

    // The three clustered-light buffers, one set per frame in flight and each
    // sized at capacity for the same reason the palette is: a storage buffer
    // descriptor has to be valid every frame whether or not the scene has
    // anything in it.
    m_lightBuffers.resize(MAX_FRAMES_IN_FLIGHT);
    m_clusterRangeBuffers.resize(MAX_FRAMES_IN_FLIGHT);
    m_lightIndexBuffers.resize(MAX_FRAMES_IN_FLIGHT);

    const auto makeStorage = [this](vk::DeviceSize bytes) {
        return std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(), bytes,
            vk::BufferUsageFlagBits::eStorageBuffer,
            VMA_MEMORY_USAGE_CPU_TO_GPU,
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    };
    // After the command pool exists, which it does by here - the uploads it
    // performs submit and wait on it.
    m_uiImages = std::make_unique<UIImageStore>(m_deviceRef, m_commandPool);

    // The world-shape vertex buffers are made on the first frame that draws a
    // shape (see the draw), so a game that never does holds none.
    m_worldShapeBuffers.resize(MAX_FRAMES_IN_FLIGHT);

    for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        m_lightBuffers[i] = makeStorage(sizeof(GpuLight) * kMaxLights);
        m_clusterRangeBuffers[i] =
            makeStorage(sizeof(uint32_t) * 2 * ClusterGrid::kClusterCount);
        m_lightIndexBuffers[i] = makeStorage(sizeof(uint32_t) * ClusterGrid::kMaxLightIndices);
    }

    // The 2D point lights: a count and kMaxLights2D records. Sized at capacity
    // like the three above, and for the same reason.
    m_light2DBuffers.resize(MAX_FRAMES_IN_FLIGHT);
    for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        m_light2DBuffers[i] = makeStorage(kLight2DBufferBytes);
    }
    m_light2DScratch.reserve(kLight2DBufferBytes);
    m_light2DGather.reserve(kMaxLights2D);
    m_light2DEntities.reserve(kMaxLights2D);

    // The shadows those lights cast, scene binding 13: a count, the per-light
    // ranges, the mask and kMaxShadows2D strips, sized at capacity likewise.
    m_shadow2DBuffers.resize(MAX_FRAMES_IN_FLIGHT);
    for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        m_shadow2DBuffers[i] = makeStorage(kShadow2DBufferBytes);
    }
    m_shadow2DScratch.reserve(kShadow2DBufferBytes);
    m_shadow2DGather.reserve(kMaxShadows2D);

    // The names a capture tool lists these under.
    const auto name = [this](const char* what, const std::vector<std::unique_ptr<VulkanBuffer>>& buffers) {
        for (size_t i = 0; i < buffers.size(); ++i) m_deviceRef.Name(buffers[i]->GetBuffer(), std::string(what) + " " + std::to_string(i));
    };
    name("Frame uniforms", m_uniformBuffers);
    name("Joint palette", m_jointPaletteBuffers);
    name("Instances", m_instanceBuffers);
    name("UV transforms", m_uvTransformBuffers);
    name("Lights", m_lightBuffers);
    name("Cluster ranges", m_clusterRangeBuffers);
    name("Light indices", m_lightIndexBuffers);
    name("2D lights", m_light2DBuffers);
    name("2D shadows", m_shadow2DBuffers);

    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Created " << m_uniformBuffers.size() << " VMA Uniform Buffers, "
              << m_jointPaletteBuffers.size() << " joint palettes ("
              << m_paletteCapacity << " matrices each) and "
              << ClusterGrid::kClusterCount << " light clusters per frame." << std::endl;
}

void VulkanRenderer::createDescriptorPool() {
    std::array<vk::DescriptorPoolSize, 4> poolSizes{};
    poolSizes[0].type = vk::DescriptorType::eUniformBuffer;
    poolSizes[0].descriptorCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT);

    // Every combined image sampler the scene layout declares, per frame in
    // flight. Material textures live in the TextureRegistry's own pool.
    //
    // Taken from the layout's own constant rather than counted again here. This
    // number was wrong: image-based lighting added bindings 8 and 9 and this
    // expression went on budgeting for the bindings that came before them, so
    // the pool was short by two per set. A pool size counts DESCRIPTORS, not
    // bindings, and a driver that hands you the allocation anyway is not the
    // same thing as being allowed to ask for it.
    poolSizes[1].type = vk::DescriptorType::eCombinedImageSampler;
    poolSizes[1].descriptorCount =
        static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT) * VulkanPipeline::kSamplersPerSceneSet;

    // Every storage buffer the scene layout declares, per frame in flight (the
    // list is at VulkanPipeline::kStorageBuffersPerSceneSet). A literal seven
    // stood here when the 2D shadows added an eighth: a lenient desktop driver
    // allocated the set anyway, SwiftShader refused it at startup.
    poolSizes[2].type = vk::DescriptorType::eStorageBuffer;
    poolSizes[2].descriptorCount =
        static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT) * VulkanPipeline::kStorageBuffersPerSceneSet;

    // The scene's depth (binding 14): the one sampled image with no sampler.
    poolSizes[3].type = vk::DescriptorType::eSampledImage;
    poolSizes[3].descriptorCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT) * VulkanPipeline::kSampledImagesPerSceneSet;

    vk::DescriptorPoolCreateInfo poolInfo{};
    poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
    poolInfo.pPoolSizes = poolSizes.data();
    poolInfo.maxSets = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT);

    m_descriptorPool = m_deviceRef.GetDevice().createDescriptorPool(poolInfo);
    SUPERSONIC_LOG_INFO("VulkanRenderer") << "DescriptorPool created successfully." << std::endl;
}

namespace {

glm::vec3 probeWorldPosition(const entt::registry& registry, entt::entity entity) {
    if (const auto* world = registry.try_get<WorldTransformComponent>(entity)) {
        return glm::vec3(world->matrix[3]);
    }
    return registry.get<TransformComponent>(entity).position;
}

// The middle of what this object actually occupies, in world space.
//
// Its BOUNDS rather than its origin: a long wall whose pivot is at one end
// belongs to the room its body is in, not to whatever is behind that corner.
glm::vec3 renderableCentre(const entt::registry& registry, entt::entity entity,
                           const RenderableComponent& renderable) {
    const glm::vec3 local = (renderable.localBoundsMin + renderable.localBoundsMax) * 0.5f;
    if (const auto* world = registry.try_get<WorldTransformComponent>(entity)) {
        return glm::vec3(world->matrix * glm::vec4(local, 1.0f));
    }
    if (const auto* transform = registry.try_get<TransformComponent>(entity)) {
        return glm::vec3(transform->getModelMatrix() * glm::vec4(local, 1.0f));
    }
    return local;
}

} // namespace

void VulkanRenderer::updateEnvironmentDescriptors() {
    if (!m_environments[0] || m_descriptorSets.empty()) return;

    // A descriptor set may be rewritten as often as you like, and may NOT be
    // rewritten while a command buffer that uses it is still executing. The
    // environment changes when a scene is loaded, so paying a full idle for it
    // costs nothing anyone can measure.
    { Profiler::DrainScope drain; m_deviceRef.GetDevice().waitIdle(); }

    // EVERY slot, whether it holds a real map or a black one. A binding
    // declared with descriptorCount N and written with fewer leaves the rest
    // undefined, and the shader is allowed to read them.
    std::array<vk::DescriptorImageInfo, VulkanPipeline::kMaxEnvironmentProbes> irradianceInfo{};
    std::array<vk::DescriptorImageInfo, VulkanPipeline::kMaxEnvironmentProbes> prefilteredInfo{};
    for (size_t i = 0; i < m_environments.size(); ++i) {
        irradianceInfo[i] = m_environments[i]->IrradianceInfo();
        prefilteredInfo[i] = m_environments[i]->PrefilteredInfo();
    }

    for (auto& set : m_descriptorSets) {
        std::array<vk::WriteDescriptorSet, 2> writes{};

        writes[0].dstSet = set;
        writes[0].dstBinding = 8;
        writes[0].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[0].descriptorCount = VulkanPipeline::kMaxEnvironmentProbes;
        writes[0].pImageInfo = irradianceInfo.data();

        writes[1].dstSet = set;
        writes[1].dstBinding = 9;
        writes[1].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[1].descriptorCount = VulkanPipeline::kMaxEnvironmentProbes;
        writes[1].pImageInfo = prefilteredInfo.data();

        m_deviceRef.GetDevice().updateDescriptorSets(writes, nullptr);
    }
}

bool VulkanRenderer::InvalidateEnvironment(const std::string& path) {
    return m_environmentSlots.Invalidate(path) > 0;
}

void VulkanRenderer::logReadAgain(size_t slot, const std::string& path, double milliseconds, bool hasMap, bool keeps) const {
    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Environment slot " << slot << ": " << path << " changed on disk and was read again in "
                                          << milliseconds << " ms"
                                          << (hasMap ? "." : (keeps ? ", and would not read: the slot keeps the cubes it had." : ", and would not read: the slot holds no map."));
}

bool VulkanRenderer::loadEnvironmentSlot(size_t slot, const std::string& path, float intensity) {
    // A slot built again because its file changed is the one a person is waiting on, and the convolution is seconds of work done inside a frame: the
    // time is logged, so a stall in a frame is one grep from its cause (S31).
    // The slot's own file, invalidated and asked for again (a stale slot asked for ANOTHER file is an ordinary load of that one).
    const bool again = m_environmentSlots.Stale(slot) && m_environmentSlots.Path(slot) == path;
    // What a failed read leaves: the cubes it had, still lighting the scene (EnvironmentSlots::Record keeps the map), or nothing where it held none.
    const bool keeps = m_environmentSlots.KeepsOnFailedRead(slot, path);
    const auto begin = std::chrono::steady_clock::now();
    // A bake made ahead for a level being prepared (SceneManager::Prepare) is taken rather than made again. One still running is waited for, which is no longer
    // than making it.
    EnvironmentBake::Baked prepared;
    const bool ahead = AssetPrefetch::Get().TakeEnvironment(AssetPrefetch::EnvironmentKey(path, intensity, m_environmentSizes), prepared);
    const bool hasMap = ahead ? m_environments[slot]->Adopt(prepared) : m_environments[slot]->Load(path, intensity, m_environmentSizes);
    if (ahead && hasMap) keepEnvironmentBake(std::move(prepared));
    if (again) {
        logReadAgain(slot, path, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count(), hasMap, keeps);
    }
    return hasMap;
}

void VulkanRenderer::SetEnvironmentLoading(EnvironmentLoading mode, std::filesystem::path cacheFolder) {
    m_environmentLoading = mode;
    m_environmentCache = std::move(cacheFolder);
}

void VulkanRenderer::SetEnvironmentBakeHook(std::function<void(const std::atomic<bool>&)> hook) {
    m_environmentBakeHook = std::move(hook);
}

void VulkanRenderer::SetEnvironmentBakeSizes(const EnvironmentBake::Sizes& sizes) {
    m_environmentSizes = sizes;
}

bool VulkanRenderer::EnvironmentLoadPending() const {
    for (size_t slot = 0; slot < m_environments.size(); ++slot) {
        if (m_environmentSlots.Pending(slot)) return true;
    }
    return false;
}

void VulkanRenderer::askEnvironmentSlot(size_t slot, const std::string& path, float intensity) {
    using Answer = decltype(m_environmentSlots)::Answer;
    // Before it is compared as well as before it is baked: a NaN equals nothing, itself included, and the slot would be loaded again every frame.
    intensity = ShaderNumbers::Colour(intensity);
    const auto asked = m_environmentSlots.Ask(slot, path, intensity);
    if (asked.answer != Answer::Start) return;
    if (!path.empty() && m_environmentLoading == EnvironmentLoading::Background) {
        m_environmentRequests[slot] = EnvironmentRequest{asked.ticket, path, intensity, std::chrono::steady_clock::now()};
        return;
    }

    bool hasMap = false;
    if (path.empty()) {
        // Back to the analytic hemisphere. The black cube stays bound; the mask is what turns it off.
        m_environments[slot]->LoadConstant(glm::vec3(0.0f));
    } else {
        hasMap = loadEnvironmentSlot(slot, path, intensity);
    }
    m_environmentSlots.Record(slot, path, intensity, hasMap);
    // The descriptors name the OLD images otherwise: loading replaces both cube images, and a descriptor written last frame points at memory that has just
    // been freed.
    updateEnvironmentDescriptors();
}

void VulkanRenderer::submitEnvironmentJob(size_t slot, EnvironmentRequest request) {
    EnvironmentJob job;
    job.slot = slot;
    job.cancel = std::make_shared<std::atomic<bool>>(false);
    // Values only: the job may outlive the renderer.
    job.result = JobSystem::SubmitValue<EnvironmentBake::Baked>(
        [path = request.path, intensity = request.intensity, sizes = m_environmentSizes, folder = m_environmentCache, cancel = job.cancel,
         hook = m_environmentBakeHook] {
            if (hook) hook(*cancel);
            return EnvironmentBake::Bake(path, intensity, sizes, /*parallel*/ true, cancel.get(), folder);
        });
    job.request = std::move(request);
    m_environmentJob = std::move(job);
}

void VulkanRenderer::applyEnvironmentJob(EnvironmentJob& job) {
    if (job.result.handle.Failed()) {
        SUPERSONIC_LOG_ERROR("EnvironmentProbe") << job.request.path << " could not be loaded: " << job.result.handle.Error() << std::endl;
        applyEnvironment(job.slot, job.request, nullptr);
        return;
    }
    applyEnvironment(job.slot, job.request, &job.result.Value());
}

void VulkanRenderer::applyEnvironment(size_t slot, const EnvironmentRequest& request, EnvironmentBake::Baked* baked) {
    const std::string& path = request.path;
    // As loadEnvironmentSlot reads them, before Record.
    const bool again = m_environmentSlots.Stale(slot) && m_environmentSlots.Path(slot) == path;
    const bool keeps = m_environmentSlots.KeepsOnFailedRead(slot, path);

    const bool hasMap = baked != nullptr && m_environments[slot]->Adopt(*baked);
    if (again) {
        logReadAgain(slot, path, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - request.asked).count(), hasMap, keeps);
    }
    m_environmentSlots.Record(slot, path, request.intensity, hasMap);
    if (!hasMap) return;
    updateEnvironmentDescriptors();
    // Only a result that was adopted is kept, so an intensity being dragged or a path being typed writes nothing on the way.
    keepEnvironmentBake(std::move(*baked));
}

void VulkanRenderer::keepEnvironmentBake(EnvironmentBake::Baked&& baked) {
    if (m_environmentCache.empty() || baked.fromCache) return;
    // In a job of its own: the file is megabytes, and the frame does not wait for a disk.
    auto kept = std::make_shared<EnvironmentBake::Baked>(std::move(baked));
    JobSystem::Submit([folder = m_environmentCache, kept] { EnvironmentCache::Store(folder, *kept); });
}

void VulkanRenderer::stepEnvironmentLoads() {
    AssetPrefetch& prefetch = AssetPrefetch::Get();
    const auto keyOf = [this](const EnvironmentRequest& request) { return AssetPrefetch::EnvironmentKey(request.path, request.intensity, m_environmentSizes); };
    // A bake made ahead (SceneManager::Prepare) is applied the frame it is ready, whatever job is running.
    for (size_t slot = 0; slot < m_environmentRequests.size(); ++slot) {
        EnvironmentRequest& request = m_environmentRequests[slot];
        if (!m_environmentSlots.Live(slot, request.ticket)) continue;
        const std::string key = keyOf(request);
        EnvironmentBake::Baked prepared;
        if (prefetch.StateOf(PrefetchKind::Environment, key) != PrefetchState::Ready || !prefetch.TakeEnvironment(key, prepared)) continue;
        applyEnvironment(slot, request, &prepared);
        request = EnvironmentRequest{};
    }

    if (m_environmentJob) {
        if (!m_environmentSlots.Live(m_environmentJob->slot, m_environmentJob->request.ticket)) {
            // Superseded or given up: told to stop, and its result is not looked at.
            m_environmentJob->cancel->store(true);
            m_environmentJob.reset();
        } else if (m_environmentJob->result.handle.IsDone()) {   // asked once a frame, never waited on
            applyEnvironmentJob(*m_environmentJob);
            m_environmentJob.reset();
        }
    }
    if (m_environmentJob) return;

    // One at a time, the scene's environment first. A request whose bake ahead is still running waits for it.
    for (size_t slot = 0; slot < m_environmentRequests.size(); ++slot) {
        EnvironmentRequest& request = m_environmentRequests[slot];
        if (!m_environmentSlots.Live(slot, request.ticket)) {
            request = EnvironmentRequest{};
            continue;
        }
        if (prefetch.StateOf(PrefetchKind::Environment, keyOf(request)) == PrefetchState::Pending) continue;
        submitEnvironmentJob(slot, std::move(request));
        request = EnvironmentRequest{};
        break;
    }
}

void VulkanRenderer::claimProbeSlots(entt::registry& registry) {
    static_assert(VulkanPipeline::kMaxEnvironmentProbes == 1 + EnvironmentBake::kProbeSlots, "SceneManager::Prepare bakes as many probes as there are slots for");
    // Slot 0 is the scene-wide environment and is never a probe.
    uint32_t nextSlot = 1;

    // Deterministic, because two probes and one free slot has to resolve the
    // same way every frame or the object between them flickers. entt's view
    // order is stable within a run, which is enough: the answer only has to be
    // consistent, not meaningful.
    const bool anyInactive = Activation::Any(registry);

    auto probes = registry.view<ReflectionProbeComponent, TransformComponent>();
    for (auto entity : probes) {
        auto& probe = registry.get<ReflectionProbeComponent>(entity);

        // A probe that is switched off lights nothing and claims no slot: it takes the same branch as one over the cap
        // and MUST set the slot to -1, not merely skip - a plain continue would leave the slot the probe held last frame,
        // and the placement loop would go on placing it.
        if (nextSlot >= VulkanPipeline::kMaxEnvironmentProbes || probe.hdriPath.empty() ||
            (anyInactive && !Activation::IsActive(registry, entity))) {
            // Over the cap, or authored but naming nothing, or switched off. Either way the
            // objects inside it fall back to the scene-wide environment rather
            // than to a slot holding somebody else's room.
            probe.resolvedSlot = -1;
            continue;
        }

        const uint32_t slot = nextSlot++;
        probe.resolvedSlot = static_cast<int32_t>(slot);
        askEnvironmentSlot(slot, probe.hdriPath, probe.intensity);
    }

    // Any slot no probe claimed this frame goes back to being nothing, or a
    // deleted probe would go on lighting whatever it used to.
    for (uint32_t slot = nextSlot; slot < VulkanPipeline::kMaxEnvironmentProbes; ++slot) {
        // BEFORE the question below: a slot whose first load is still running has no path and no map, and its result would be adopted for a probe that is gone.
        m_environmentSlots.Cancel(slot);
        if (!m_environmentSlots.NeedsClearing(slot)) continue;
        m_environmentSlots.Clear(slot);
        m_environments[slot]->LoadConstant(glm::vec3(0.0f));
        updateEnvironmentDescriptors();
    }
}

void VulkanRenderer::placeProbes(entt::registry& registry) {
    const bool anyInactive = Activation::Any(registry);
    auto probes = registry.view<ReflectionProbeComponent, TransformComponent>();

    // The probes that can light anything, placed ONCE: where each is and how
    // far it reaches, in the view's order. This used to be looked up again for
    // every object - a registry lookup and a world position per probe per
    // renderable per frame - and most scenes have no probe at all, so every
    // object's centre was computed for a loop that then ran zero times.
    struct PlacedProbe {
        glm::vec3 origin{0.0f};
        glm::vec3 extent{0.0f};
        int32_t slot{0};
    };
    std::array<PlacedProbe, VulkanPipeline::kMaxEnvironmentProbes> placed{};
    size_t placedCount = 0;
    for (auto probeEntity : probes) {
        const auto& probe = registry.get<ReflectionProbeComponent>(probeEntity);
        if (probe.resolvedSlot < 0) continue;
        const auto slot = static_cast<size_t>(probe.resolvedSlot);
        // Placed only with cubes of its own file: a slot handed to another probe holds the old ones while the new file loads, and would light this room with
        // another room's environment. A re-read of the same file keeps the probe placed.
        if (!m_environmentSlots.HasMap(slot) || m_environmentSlots.Path(slot) != probe.hdriPath) continue;
        if (placedCount >= placed.size()) break;   // every slot is claimed by now
        placed[placedCount++] = PlacedProbe{probeWorldPosition(registry, probeEntity),
                                            glm::abs(probe.halfExtent), probe.resolvedSlot};
    }

    // And now every object picks one.
    for (auto entity : registry.view<RenderableComponent>()) {
        auto& renderable = registry.get<RenderableComponent>(entity);
        renderable.probeSlot = 0;
        if (placedCount == 0) continue;
        // Not drawn, so it needs no probe: this is the per-object loop, and the work worth skipping.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        const glm::vec3 centre = renderableCentre(registry, entity, renderable);

        for (size_t i = 0; i < placedCount; ++i) {
            const PlacedProbe& probe = placed[i];
            const glm::vec3 offset = glm::abs(centre - probe.origin);
            if (offset.x <= probe.extent.x && offset.y <= probe.extent.y && offset.z <= probe.extent.z) {
                // The FIRST containing probe wins, not the nearest. With two
                // slots there is at most one overlap to resolve and "first" is
                // stable; a nearest-centre rule would swap the answer as an
                // object crosses the midpoint between two probes, which is a
                // visible pop in the middle of a room rather than at its door.
                renderable.probeSlot = probe.slot;
                break;
            }
        }
    }
}

// The three bindings that name the shadow maps (1 the sun's cascades, 3 the point lamps' cubes, 4 the spot lamps' array), written into every scene set. Apart from the rest
// because replacing the maps (ApplyShadowResolution) writes exactly these again, into sets no frame is using.
void VulkanRenderer::writeShadowDescriptors() {
    vk::DescriptorImageInfo shadowInfo{};
    // The shadow render pass leaves the image in this layout.
    shadowInfo.imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    shadowInfo.imageView = m_shadowMap->GetImageView();
    shadowInfo.sampler = m_shadowMap->GetSampler();

    if (!shadowInfo.sampler || !shadowInfo.imageView) {
        throw std::runtime_error("Shadow map is missing a sampler or view; the descriptor write would fault!");
    }

    const std::vector<vk::DescriptorImageInfo>& pointShadowInfos = m_pointShadowMap->GetDescriptorInfos();

    vk::DescriptorImageInfo spotShadowInfo{};
    spotShadowInfo.imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    spotShadowInfo.imageView = m_spotShadowMap->GetImageView();
    spotShadowInfo.sampler = m_spotShadowMap->GetSampler();

    for (const vk::DescriptorSet set : m_descriptorSets) {
        std::array<vk::WriteDescriptorSet, 3> writes{};

        writes[0].dstSet = set;
        writes[0].dstBinding = 1;
        writes[0].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[0].descriptorCount = 1;
        writes[0].pImageInfo = &shadowInfo;

        // Every slot is written whether a light is using it or not: reading an
        // unwritten descriptor is undefined behaviour even inside a branch the
        // shader never takes.
        writes[1].dstSet = set;
        writes[1].dstBinding = 3;
        writes[1].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[1].descriptorCount = static_cast<uint32_t>(pointShadowInfos.size());
        writes[1].pImageInfo = pointShadowInfos.data();

        writes[2].dstSet = set;
        writes[2].dstBinding = 4;
        writes[2].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[2].descriptorCount = 1;
        writes[2].pImageInfo = &spotShadowInfo;

        m_deviceRef.GetDevice().updateDescriptorSets(writes, nullptr);
    }
}

void VulkanRenderer::createDescriptorSets() {
    const std::vector<vk::DescriptorSetLayout> layouts(MAX_FRAMES_IN_FLIGHT, m_pipeline->GetSceneSetLayout());

    vk::DescriptorSetAllocateInfo allocInfo{};
    allocInfo.descriptorPool = m_descriptorPool;
    allocInfo.descriptorSetCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT);
    allocInfo.pSetLayouts = layouts.data();

    m_descriptorSets = m_deviceRef.GetDevice().allocateDescriptorSets(allocInfo);

    for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        vk::DescriptorBufferInfo bufferInfo{};
        bufferInfo.buffer = m_uniformBuffers[i]->GetBuffer();
        bufferInfo.offset = 0;
        bufferInfo.range = sizeof(UniformBufferObject);

        vk::DescriptorBufferInfo paletteInfo{};
        paletteInfo.buffer = m_jointPaletteBuffers[i]->GetBuffer();
        paletteInfo.offset = 0;
        paletteInfo.range = static_cast<vk::DeviceSize>(sizeof(glm::mat4)) * m_paletteCapacity;

        std::array<vk::DescriptorImageInfo, VulkanPipeline::kMaxEnvironmentProbes>
            irradianceInfo{};
        std::array<vk::DescriptorImageInfo, VulkanPipeline::kMaxEnvironmentProbes>
            prefilteredInfo{};
        for (size_t slot = 0; slot < m_environments.size(); ++slot) {
            irradianceInfo[slot] = m_environments[slot]->IrradianceInfo();
            prefilteredInfo[slot] = m_environments[slot]->PrefilteredInfo();
        }

        vk::DescriptorBufferInfo instanceInfo{};
        instanceInfo.buffer = m_instanceBuffers[i]->GetBuffer();
        instanceInfo.offset = 0;
        instanceInfo.range = sizeof(PushConstantData) * kMaxInstances;

        vk::DescriptorBufferInfo uvTransformInfo{};
        uvTransformInfo.buffer = m_uvTransformBuffers[i]->GetBuffer();
        uvTransformInfo.offset = 0;
        uvTransformInfo.range = sizeof(UvTransform) * kMaxUvTransforms;

        vk::DescriptorBufferInfo light2DInfo{};
        light2DInfo.buffer = m_light2DBuffers[i]->GetBuffer();
        light2DInfo.offset = 0;
        light2DInfo.range = kLight2DBufferBytes;

        vk::DescriptorBufferInfo shadow2DInfo{};
        shadow2DInfo.buffer = m_shadow2DBuffers[i]->GetBuffer();
        shadow2DInfo.offset = 0;
        shadow2DInfo.range = kShadow2DBufferBytes;

        std::array<vk::WriteDescriptorSet, 11> writes{};

        writes[0].dstSet = m_descriptorSets[i];
        writes[0].dstBinding = 0;
        writes[0].descriptorType = vk::DescriptorType::eUniformBuffer;
        writes[0].descriptorCount = 1;
        writes[0].pBufferInfo = &bufferInfo;

        writes[1].dstSet = m_descriptorSets[i];
        writes[1].dstBinding = 2;
        writes[1].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[1].descriptorCount = 1;
        writes[1].pBufferInfo = &paletteInfo;

        const std::array<vk::DescriptorBufferInfo, 3> clusterInfos = {
            vk::DescriptorBufferInfo{m_lightBuffers[i]->GetBuffer(), 0,
                                     sizeof(GpuLight) * kMaxLights},
            vk::DescriptorBufferInfo{m_clusterRangeBuffers[i]->GetBuffer(), 0,
                                     sizeof(uint32_t) * 2 * ClusterGrid::kClusterCount},
            vk::DescriptorBufferInfo{m_lightIndexBuffers[i]->GetBuffer(), 0,
                                     sizeof(uint32_t) * ClusterGrid::kMaxLightIndices},
        };
        for (uint32_t b = 0; b < clusterInfos.size(); ++b) {
            writes[2 + b].dstSet = m_descriptorSets[i];
            writes[2 + b].dstBinding = 5 + b;
            writes[2 + b].descriptorType = vk::DescriptorType::eStorageBuffer;
            writes[2 + b].descriptorCount = 1;
            writes[2 + b].pBufferInfo = &clusterInfos[b];
        }

        writes[5].dstSet = m_descriptorSets[i];
        writes[5].dstBinding = 8;
        writes[5].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[5].descriptorCount = VulkanPipeline::kMaxEnvironmentProbes;
        writes[5].pImageInfo = irradianceInfo.data();

        writes[6].dstSet = m_descriptorSets[i];
        writes[6].dstBinding = 9;
        writes[6].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[6].descriptorCount = VulkanPipeline::kMaxEnvironmentProbes;
        writes[6].pImageInfo = prefilteredInfo.data();

        writes[7].dstSet = m_descriptorSets[i];
        writes[7].dstBinding = 10;
        writes[7].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[7].descriptorCount = 1;
        writes[7].pBufferInfo = &uvTransformInfo;

        writes[8].dstSet = m_descriptorSets[i];
        writes[8].dstBinding = 11;
        writes[8].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[8].descriptorCount = 1;
        writes[8].pBufferInfo = &instanceInfo;

        writes[9].dstSet = m_descriptorSets[i];
        writes[9].dstBinding = 12;
        writes[9].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[9].descriptorCount = 1;
        writes[9].pBufferInfo = &light2DInfo;

        writes[10].dstSet = m_descriptorSets[i];
        writes[10].dstBinding = 13;
        writes[10].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[10].descriptorCount = 1;
        writes[10].pBufferInfo = &shadow2DInfo;

        // The compact set has no clustered-light bindings to write.
        std::vector<vk::WriteDescriptorSet> declared;
        for (const vk::WriteDescriptorSet& write : writes) {
            if (m_deviceRef.UsesCompactSceneSet() && write.dstBinding >= 5 && write.dstBinding <= 7) continue;
            declared.push_back(write);
        }
        m_deviceRef.GetDevice().updateDescriptorSets(declared, nullptr);
        // Binding 14 is never left unwritten: the stand-in until a frame records the prepass.
        writeSceneDepthBinding(static_cast<uint32_t>(i), m_depthPrepass->GetStandInView(), 0);
    }
    writeShadowDescriptors();

    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Allocated and updated " << m_descriptorSets.size() << " scene DescriptorSets." << std::endl;
}

glm::vec3 VulkanRenderer::gatherLights(entt::registry& registry, UniformBufferObject& ubo,
                                       std::vector<GpuLight>& outLights,
                                       std::vector<PointShadowCaster>& outCasters,
                                       std::vector<SpotShadowCaster>& outSpots) const {
    outCasters.clear();
    outSpots.clear();
    int count = 0;
    glm::vec3 shadowDirection(0.0f, 1.0f, 0.0f);
    bool haveShadowCaster = false;

    // Chosen before the loop, so it does not depend on which light the packing
    // order happens to put in slot 0 - and so the directional-light swap below
    // cannot skip past it.
    if (const auto ambientLight = FindAmbientLight(registry); ambientLight != entt::null) {
        const auto& source = registry.get<LightComponent>(ambientLight);
        ubo.ambientColor = glm::vec4(ShaderNumbers::Colour(source.ambient), 1.0f);
        ubo.ambientGround = glm::vec4(ShaderNumbers::Colour(source.ambientGround), 1.0f);
    }

    // Where a light actually is.
    //
    // This read TransformComponent, which is LOCAL to the parent, so a lamp
    // parented to anything was positioned by its offset within that parent
    // rather than by where the parent had put it - a torch attached to a
    // character lit the world origin while the character walked away from it.
    //
    // Everything else downstream already reads the world matrix: the scene
    // pass, both shadow passes, picking and the gizmo. Lights were the single
    // exception, and it was listed as a known departure rather than fixed.
    //
    // Falls back to the local transform when there is no world matrix yet,
    // which is the same answer for an unparented light and the only answer
    // available before the first resolve.
    // Which eight, when the scene has more than the UBO's fixed array holds.
    // The rule and the reason both live in core/LightSelection.hpp, where a
    // suite can reach them - this used to be an implicit consequence of the
    // order EnTT happens to walk a pool in.
    const std::vector<entt::entity> chosen =
        SelectLights(registry, glm::vec3(ubo.cameraPosition), static_cast<size_t>(kMaxLights));

    // Said once per change rather than once per frame. Silence is what made
    // the old behaviour so hard to account for.
    // Lights that exist for the scene: a switched-off one is neither selected nor counted in the over-cap message.
    size_t authored = registry.view<LightComponent>().size();
    if (Activation::Any(registry) || FogAsks(registry, &FogExtras::lights)) {
        authored = 0;
        for (const auto entity : registry.view<LightComponent>()) {
            if (Activation::IsActive(registry, entity) && !FogHidesPart(registry, entity, &FogExtras::lights)) ++authored;
        }
    }
    if (authored > static_cast<size_t>(kMaxLights)) {
        if (m_lightCapReportedFor != authored) {
            m_lightCapReportedFor = authored;
            SUPERSONIC_LOG_WARN("VulkanRenderer")
                << "Scene has " << authored << " lights and the shader takes " << kMaxLights
                << "; keeping the " << kMaxLights << " most relevant to the camera." << std::endl;
        }
    } else {
        m_lightCapReportedFor = 0;
    }

    // The first directional light is the shadow caster, and is deliberately
    // placed at index 0 because the shader only shadows lights[0].
    for (const auto entity : chosen) {
        if (count >= kMaxLights) break;
        const auto& light = registry.get<LightComponent>(entity);

        GpuLight gpu{};
        if (light.type == static_cast<int>(LightType::Spot)) {
            const glm::vec3 position = LightWorldPosition(registry, entity);
            // A spot needs a position AND an aim, so w = 2 tells the shader to
            // read spotDirection as well and apply the cone.
            gpu.positionOrDirection = glm::vec4(position, 2.0f);

            const glm::vec3 aim = ShaderNumbers::Aim(light.direction, glm::vec3(0.0f, -1.0f, 0.0f));
            const auto [inner, outer] = ShaderNumbers::SpotHalfAngles(light.innerAngle, light.outerAngle, LightComponent{}.innerAngle, LightComponent{}.outerAngle);

            // Cosines rather than angles: the shader compares a dot product,
            // and doing the trigonometry here costs nothing per frame instead
            // of an inverse cosine per fragment per light.
            gpu.spotDirection = glm::vec4(aim, std::cos(outer));
            gpu.attenuation.z = std::cos(inner);

            if (light.castsShadow && outSpots.size() < m_shadowBudget.spot) {
                const auto slot = static_cast<uint32_t>(outSpots.size());
                const glm::mat4 viewProj =
                    SpotLight::BuildViewProj(position, aim, outer, light.range);

                outSpots.push_back({ viewProj, slot });
                (slot < SpotLight::kViewProjsInPlace ? ubo.spotViewProj[slot] : ubo.spotViewProjHi[slot - SpotLight::kViewProjsInPlace]) = viewProj;
                gpu.attenuation.w = static_cast<float>(slot);
            }
        } else if (light.type == static_cast<int>(LightType::Point)) {
            const glm::vec3 position = LightWorldPosition(registry, entity);
            gpu.positionOrDirection = glm::vec4(position, 1.0f);

            // First come, first served, up to the fixed number of cubes. A
            // light that misses out simply does not cast, which is visible and
            // predictable - unlike reallocating images mid-frame to fit it.
            if (light.castsShadow && outCasters.size() < m_shadowBudget.point) {
                const auto slot = static_cast<uint32_t>(outCasters.size());
                outCasters.push_back({ position, light.range, slot });
                gpu.attenuation.y = static_cast<float>(slot);
            }
        } else {
            const glm::vec3 dir = ShaderNumbers::Aim(light.direction, glm::vec3(0.0f, 1.0f, 0.0f));
            gpu.positionOrDirection = glm::vec4(dir, 0.0f);

            if (!haveShadowCaster && light.castsShadow) {
                shadowDirection = dir;
                haveShadowCaster = true;
                // Swap into slot 0 so the shadowed light is the one the shader
                // applies the shadow factor to.
                if (count != 0) {
                    outLights.push_back(outLights[0]);
                    outLights[0] = gpu;
                    outLights[0].colorAndIntensity = ShaderNumbers::Light(light.color, light.intensity);
                    outLights[0].attenuation = glm::vec4(light.range, -1.0f, 0.0f, 0.0f);
                    ++count;
                    continue;
                }
            }
        }

        gpu.colorAndIntensity = ShaderNumbers::Light(light.color, light.intensity);
        // Only x is rewritten. y, z and w carry the cube slot, the spot's
        // inner cone and the spot's shadow slot, all assigned above - and
        // overwriting the lot is exactly the bug that once made every point
        // light report cube slot 0.
        gpu.attenuation.x = light.range;
        outLights.push_back(gpu);

        ++count;
    }

    if (count == 0) {
        // No lights authored: fall back to a single overhead key light so the
        // scene is not simply black.
        GpuLight key{};
        key.positionOrDirection = glm::vec4(glm::normalize(glm::vec3(0.6f, 1.0f, 0.5f)), 0.0f);
        key.colorAndIntensity = glm::vec4(1.0f, 0.95f, 0.88f, 1.5f);
        key.attenuation = glm::vec4(25.0f, -1.0f, 0.0f, 0.0f);
        outLights.push_back(key);
        ubo.ambientColor = glm::vec4(0.12f, 0.12f, 0.14f, 1.0f);
        ubo.ambientGround = glm::vec4(0.10f, 0.09f, 0.08f, 1.0f);
        shadowDirection = glm::normalize(glm::vec3(0.6f, 1.0f, 0.5f));
        count = 1;
    }

    // The effects world's flashes and pulses (HP9, core/EffectsWorld.hpp): point and spot lights into the slots the simulation's lights left, never a shadow. A game that plays none has none.
    if (const EffectsWorld* effects = EffectsWorld::Find(std::as_const(registry)); effects != nullptr && count < kMaxLights) {
        const std::vector<entt::entity> hidden = effects->HiddenByFog(registry, &FogExtras::lights);
        for (const entt::entity entity : effects->Lights(static_cast<size_t>(kMaxLights - count), &hidden)) {
            const entt::registry& world = effects->Registry();
            const auto& light = world.get<LightComponent>(entity);
            const glm::vec3 position = LightWorldPosition(world, entity);
            const bool spot = light.type == static_cast<int>(LightType::Spot);
            GpuLight gpu{};   // its cube slot and spot slot stay -1
            gpu.positionOrDirection = glm::vec4(position, spot ? 2.0f : 1.0f);
            if (spot) {
                const glm::vec3 aim = ShaderNumbers::Aim(light.direction, glm::vec3(0.0f, -1.0f, 0.0f));
                const auto [inner, outer] = ShaderNumbers::SpotHalfAngles(light.innerAngle, light.outerAngle, LightComponent{}.innerAngle, LightComponent{}.outerAngle);
                gpu.spotDirection = glm::vec4(aim, std::cos(outer));
                gpu.attenuation.z = std::cos(inner);
            }
            gpu.attenuation.x = light.range;
            gpu.colorAndIntensity = ShaderNumbers::Light(light.color, light.intensity);
            outLights.push_back(gpu);
            ++count;
        }
    }

    // y is how many of the leading entries are DIRECTIONAL. Those are never
    // clustered - a light that reaches everywhere is in every froxel, and
    // recording that would cost one index per cluster to say nothing - so the
    // fragment loops them unconditionally and takes the rest from its own
    // cluster. SelectLights already sorts directionals first and the shadow
    // swap above only moves one directional to the front, so the prefix holds
    // without a second pass to establish it.
    uint32_t directionalCount = 0;
    while (directionalCount < outLights.size() &&
           outLights[directionalCount].positionOrDirection.w < 0.5f) {
        ++directionalCount;
    }

    // Checked, not assumed. The prefix holds because of what two OTHER functions
    // do - SelectLights sorts directionals first, and the shadow swap above only
    // ever moves one directional to the front - and nothing at this seam would
    // notice if either changed.
    //
    // A directional landing after a local would be clustered as though it were a
    // point light: its "position" is a direction vector, its radius is its
    // range, and the froxels it lands in have nothing to do with where it
    // shines. The scene would light wrongly and quietly.
    for (size_t i = directionalCount; i < outLights.size(); ++i) {
        if (outLights[i].positionOrDirection.w < 0.5f) {
            SUPERSONIC_LOG_ERROR("VulkanRenderer")
                << "A directional light is at index " << i << ", past the " << directionalCount
                << " the froxel grid treats as the unclustered prefix. It will be clustered as "
                << "if it had a position and will not light the scene correctly." << std::endl;
            break;
        }
    }

    ubo.lightCount = glm::vec4(static_cast<float>(count),
                               static_cast<float>(directionalCount), 0.0f, 0.0f);
    return shadowDirection;
}

void VulkanRenderer::initImGui() {
    // 1. Create Dedicated Descriptor Pool for ImGui
    std::array<vk::DescriptorPoolSize, 11> poolSizes = {{
        { vk::DescriptorType::eSampler, 1000 },
        { vk::DescriptorType::eCombinedImageSampler, 1000 },
        { vk::DescriptorType::eSampledImage, 1000 },
        { vk::DescriptorType::eStorageImage, 1000 },
        { vk::DescriptorType::eUniformTexelBuffer, 1000 },
        { vk::DescriptorType::eStorageTexelBuffer, 1000 },
        { vk::DescriptorType::eUniformBuffer, 1000 },
        { vk::DescriptorType::eStorageBuffer, 1000 },
        { vk::DescriptorType::eUniformBufferDynamic, 1000 },
        { vk::DescriptorType::eStorageBufferDynamic, 1000 },
        { vk::DescriptorType::eInputAttachment, 1000 }
    }};

    vk::DescriptorPoolCreateInfo poolInfo{};
    // ImGui_ImplVulkan_RemoveTexture frees individual sets, which requires this.
    poolInfo.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    poolInfo.maxSets = 1000 * static_cast<uint32_t>(poolSizes.size());
    poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
    poolInfo.pPoolSizes = poolSizes.data();

    m_imguiPool = m_deviceRef.GetDevice().createDescriptorPool(poolInfo);

    // 2. Setup ImGui Context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    // Fonts are built BEFORE the Vulkan backend is initialised. Adding a font
    // afterwards means destroying and re-uploading a font texture the backend
    // may already have recorded into an unsubmitted command buffer - the same
    // class of use-after-free that the offscreen target's descriptor set caused
    // twice in this renderer.
    //
    // The DPI scale comes from the monitor GLFW put the window on, so the
    // editor is legible on a 4K panel instead of being rendered at a third the
    // intended size.
    float dpiScale = 1.0f;
#if SUPERSONIC_WINDOW_GLFW
    if (GLFWmonitor* monitor = glfwGetPrimaryMonitor()) {
        float xScale = 1.0f;
        float yScale = 1.0f;
        glfwGetMonitorContentScale(monitor, &xScale, &yScale);
        if (xScale > 0.0f) dpiScale = xScale;
    }
#endif

    // Whoever owns the UI decides how it looks. See UiStyleCallback for why
    // this is a callback and why it has to happen exactly here.
    if (m_styleUi) m_styleUi(dpiScale);

    // 3. Init ImGui GLFW and Vulkan Backends
#if SUPERSONIC_WINDOW_GLFW
    ImGui_ImplGlfw_InitForVulkan(m_windowRef.GetNativeWindow(), true);
#else
    // No platform backend for a borrowed window: NewImGuiFrame sets the display
    // size and the clock, and the platform feeds the pointer as it arrives.
    io.BackendPlatformName = "supersonic_native_surface";
#endif

    ImGui_ImplVulkan_InitInfo initInfo{};
    // The instance's version (the backend would assume the headers', which are newer).
    initInfo.ApiVersion = m_deviceRef.GetInstanceApiVersion();
    initInfo.Instance = static_cast<VkInstance>(m_deviceRef.GetInstance());
    initInfo.PhysicalDevice = static_cast<VkPhysicalDevice>(m_deviceRef.GetPhysicalDevice());
    initInfo.Device = static_cast<VkDevice>(m_deviceRef.GetDevice());
    initInfo.QueueFamily = m_deviceRef.GetQueueFamilyIndices().graphicsFamily.value();
    initInfo.Queue = static_cast<VkQueue>(m_deviceRef.GetGraphicsQueue());
    initInfo.PipelineCache = static_cast<VkPipelineCache>(m_pipelineCache->Get());
    initInfo.DescriptorPool = static_cast<VkDescriptorPool>(m_imguiPool);
    initInfo.MinImageCount = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT);
    initInfo.ImageCount = static_cast<uint32_t>(m_swapchainRef.GetImages().size());
    initInfo.PipelineInfoMain.Subpass = 0;
    initInfo.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    initInfo.PipelineInfoMain.RenderPass = static_cast<VkRenderPass>(m_renderPass);

    // Named before the driver is asked, as the engine's own pipelines are: the backend compiles one here, and a
    // result it cannot use is otherwise dropped without a word (it asks for a check function, and had none).
    initInfo.CheckVkResultFn = [](VkResult result) {
        if (result != VK_SUCCESS) {
            SUPERSONIC_LOG_ERROR("ImGui") << "Vulkan call returned " << static_cast<int>(result);
        }
    };
    SUPERSONIC_LOG_INFO("VulkanRenderer") << "Initialising the ImGui Vulkan backend (it compiles its own pipeline)..." << std::endl;
    ImGui_ImplVulkan_Init(&initInfo);

    SUPERSONIC_LOG_INFO("VulkanRenderer") << "ImGui Docking & Vulkan backend initialized successfully." << std::endl;
}

void VulkanRenderer::NewImGuiFrame() {
    // S13: the UI font faces a table queued (core/UIFonts.hpp) are built into the atlas here, before ImGui::NewFrame: the point in the frame where adding a font
    // cannot land inside a frame ImGui is building (the atlas is locked from NewFrame to EndFrame). The comment at the top of the setup above is about adding
    // fonts BEFORE the backend exists; the backend this engine vendors makes and updates its font texture from the atlas as it changes, which is what makes
    // an add here sound on paper. Whether it comes before or after the backend's own NewFrame below is NOT something the cloud's checks can tell (a mutant that moves
    // it survived on lavapipe); it is kept first. That adding a font here is sound on a real GPU under the validation layers is a step of the local handoff.
    UIFonts::FlushPending();
    ImGui_ImplVulkan_NewFrame();
#if SUPERSONIC_WINDOW_GLFW
    ImGui_ImplGlfw_NewFrame();
#else
    {
        // What ImGui_ImplGlfw_NewFrame would have set. The display is the
        // swapchain's size, the size the draw data is rendered at - which the
        // game view hands on to the offscreen target - and the pointer the
        // platform feeds is in the same window pixels.
        ImGuiIO& io = ImGui::GetIO();
        const vk::Extent2D extent = m_swapchainRef.GetExtent();
        io.DisplaySize = ImVec2(static_cast<float>(extent.width), static_cast<float>(extent.height));
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        static double lastTime = 0.0;
        const double now = m_windowRef.GetTime();
        const float elapsed = lastTime > 0.0 ? static_cast<float>(now - lastTime) : 1.0f / 60.0f;
        io.DeltaTime = elapsed > 1.0e-4f ? elapsed : 1.0e-4f;
        lastTime = now;
    }
#endif
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();
}

// An unclaimed shadow slot draws nothing, and signs for nothing.
static const std::vector<RenderSystem::ShadowCaster> kNoCasters;

// Posts the frame's local lights (m_lightScratch past the directional ones) into the froxels of one view's lens, into that view's buffers (HP2).
void VulkanRenderer::assignClusters(const glm::mat4& viewMatrix, const CameraComponent& camera, uint32_t directionalCount,
                                    VulkanBuffer& ranges, VulkanBuffer& indices, uint32_t& overflowReportedFor) {
    m_localLightScratch.clear();
    for (size_t i = directionalCount; i < m_lightScratch.size(); ++i) {
        const GpuLight& light = m_lightScratch[i];
        ClusterGrid::LocalLight local;
        // Into VIEW space, with z as positive distance in FRONT of the camera -
        // which is the negated z of a right-handed view space, and the single
        // easiest sign in this file to get backwards.
        const glm::vec3 viewPosition =
            glm::vec3(viewMatrix * glm::vec4(glm::vec3(light.positionOrDirection), 1.0f));
        local.viewPosition = glm::vec3(viewPosition.x, viewPosition.y, -viewPosition.z);
        // The range, which is already a hard cutoff in the shader - so a sphere
        // of exactly that radius is not an approximation of the light's reach,
        // it is its reach.
        local.radius = light.attenuation.x;
        m_localLightScratch.push_back(local);
    }

    // The volume the grid cuts up, taken from the camera's OWN projection.
    //
    // This was tan(fov/2) unconditionally, and `fov` is a field an orthographic
    // camera never reads - so a 2D scene's froxels were a pyramid fitted to a
    // number nothing had set for it, and its point and spot lights were
    // gathered for the wrong screen tiles. See ClusterGrid::ViewVolume.
    const float aspect = std::max(camera.aspect, 0.0001f);
    const ClusterGrid::ViewVolume volume =
        camera.isOrthographic()
            ? ClusterGrid::ViewVolume::Orthographic(camera.orthoHeight, aspect)
            : ClusterGrid::ViewVolume::Perspective(
                  std::tan(glm::radians(camera.fov) * 0.5f), aspect);

    const ClusterGrid::Assignment assignment = ClusterGrid::Assign(
        m_localLightScratch, camera.nearPlane, camera.farPlane, volume);

    if (assignment.dropped > 0 && overflowReportedFor != assignment.dropped) {
        overflowReportedFor = assignment.dropped;
        SUPERSONIC_LOG_WARN("VulkanRenderer")
            << "The froxel index list is full: " << assignment.dropped
            << " light-cluster pairs were dropped, so part of the frame is missing light. "
            << "Raise ClusterGrid::kMaxLightIndices." << std::endl;
    }

    // Indices are made ABSOLUTE here rather than in the shader. The assignment
    // numbered the local lights from zero, because it was handed only those;
    // the fragment indexes one array holding the directionals first.
    m_lightIndexScratch.clear();
    m_lightIndexScratch.reserve(assignment.indices.size());
    for (const uint32_t local : assignment.indices) {
        m_lightIndexScratch.push_back(local + directionalCount);
    }

    ranges.UploadData(
        assignment.clusters.data(),
        sizeof(ClusterGrid::ClusterRange) * assignment.clusters.size());
    if (!m_lightIndexScratch.empty()) {
        indices.UploadData(
            m_lightIndexScratch.data(), sizeof(uint32_t) * m_lightIndexScratch.size());
    }
}

// HP2: an overlay view's own UBO, froxels and scene set for this frame. The frame's fence was waited on, so nothing still reads them. The set is the
// main view's, copied, with the view's own UBO and froxels, and the scene depth's far-plane stand-in: an overlay has no depth of the scene to read.
vk::DescriptorSet VulkanRenderer::prepareOverlayView(std::size_t view, const UniformBufferObject& scene, const CameraComponent& camera,
                                                     uint32_t width, uint32_t height) {
    const vk::Device device = m_deviceRef.GetDevice();
    OverlayViewResources& own = m_overlayViews[m_currentFrame][view];
    if (!own.set) {
        if (!m_overlayPool) {
            constexpr uint32_t kSets = static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT) * static_cast<uint32_t>(kViewSlots);
            const std::array<vk::DescriptorPoolSize, 4> sizes = {
                vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, kSets},
                vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, kSets * VulkanPipeline::kSamplersPerSceneSet},
                vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, kSets * VulkanPipeline::kStorageBuffersPerSceneSet},
                vk::DescriptorPoolSize{vk::DescriptorType::eSampledImage, kSets * VulkanPipeline::kSampledImagesPerSceneSet}};
            vk::DescriptorPoolCreateInfo info{};
            info.poolSizeCount = static_cast<uint32_t>(sizes.size());
            info.pPoolSizes = sizes.data();
            info.maxSets = kSets;
            m_overlayPool = device.createDescriptorPool(info);
        }
        const auto make = [this](vk::DeviceSize bytes, vk::BufferUsageFlags usage) {
            return std::make_unique<VulkanBuffer>(m_deviceRef.GetAllocator(), bytes, usage, VMA_MEMORY_USAGE_CPU_TO_GPU,
                                                  VMA_ALLOCATION_CREATE_MAPPED_BIT);
        };
        own.uniform = make(sizeof(UniformBufferObject), vk::BufferUsageFlagBits::eUniformBuffer);
        own.clusterRanges = make(sizeof(uint32_t) * 2 * ClusterGrid::kClusterCount, vk::BufferUsageFlagBits::eStorageBuffer);
        own.lightIndices = make(sizeof(uint32_t) * ClusterGrid::kMaxLightIndices, vk::BufferUsageFlagBits::eStorageBuffer);
        m_deviceRef.Name(own.uniform->GetBuffer(), "Overlay view uniforms");
        m_deviceRef.Name(own.clusterRanges->GetBuffer(), "Overlay view cluster ranges");
        m_deviceRef.Name(own.lightIndices->GetBuffer(), "Overlay view light indices");
        const vk::DescriptorSetLayout layout = m_pipeline->GetSceneSetLayout();
        vk::DescriptorSetAllocateInfo allocate{};
        allocate.descriptorPool = m_overlayPool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = &layout;
        own.set = device.allocateDescriptorSets(allocate).front();
    }

    UniformBufferObject ubo = scene;
    ubo.view = camera.getViewMatrix();
    ubo.proj = camera.getProjectionMatrix();
    ubo.cameraPosition = glm::vec4(camera.position, 1.0f);
    ubo.clusterParams = glm::vec4(static_cast<float>(width), static_cast<float>(height), camera.nearPlane, camera.farPlane);
    own.uniform->UploadData(&ubo, sizeof(ubo));
    assignClusters(ubo.view, camera, static_cast<uint32_t>(ubo.lightCount.y), *own.clusterRanges, *own.lightIndices,
                   m_clusterOverflowReportedFor[1 + view]);

    const bool compact = m_deviceRef.UsesCompactSceneSet();
    std::vector<vk::CopyDescriptorSet> copies;
    for (const vk::DescriptorSetLayoutBinding& binding : VulkanPipeline::SceneSetLayoutBindings(compact)) {
        if (binding.binding == 0 || binding.binding == 6 || binding.binding == 7 || binding.binding == VulkanPipeline::kSceneDepthBinding) continue;
        copies.push_back(vk::CopyDescriptorSet{m_descriptorSets[m_currentFrame], binding.binding, 0, own.set, binding.binding, 0,
                                               binding.descriptorCount});
    }
    const vk::DescriptorBufferInfo uniformInfo{own.uniform->GetBuffer(), 0, sizeof(UniformBufferObject)};
    const vk::DescriptorBufferInfo rangeInfo{own.clusterRanges->GetBuffer(), 0, sizeof(uint32_t) * 2 * ClusterGrid::kClusterCount};
    const vk::DescriptorBufferInfo indexInfo{own.lightIndices->GetBuffer(), 0, sizeof(uint32_t) * ClusterGrid::kMaxLightIndices};
    const vk::DescriptorImageInfo standIn{{}, m_depthPrepass->GetStandInView(), vk::ImageLayout::eDepthStencilReadOnlyOptimal};
    std::vector<vk::WriteDescriptorSet> writes;
    const auto write = [&](uint32_t binding, vk::DescriptorType type, const vk::DescriptorBufferInfo* buffer, const vk::DescriptorImageInfo* image) {
        vk::WriteDescriptorSet entry{};
        entry.dstSet = own.set;
        entry.dstBinding = binding;
        entry.descriptorCount = 1;
        entry.descriptorType = type;
        entry.pBufferInfo = buffer;
        entry.pImageInfo = image;
        writes.push_back(entry);
    };
    write(0, vk::DescriptorType::eUniformBuffer, &uniformInfo, nullptr);
    if (!compact) {
        write(6, vk::DescriptorType::eStorageBuffer, &rangeInfo, nullptr);
        write(7, vk::DescriptorType::eStorageBuffer, &indexInfo, nullptr);
    }
    write(VulkanPipeline::kSceneDepthBinding, vk::DescriptorType::eSampledImage, nullptr, &standIn);
    device.updateDescriptorSets(writes, copies);
    return own.set;
}

namespace {
// Whether a command of the UI's frame draws the texture `handle`: a HUD image, or the inspector's preview.
bool DrawsTexture(const ImDrawData* data, ImTextureID handle) {
    if (data == nullptr) return false;
    for (int i = 0; i < data->CmdListsCount; ++i) {
        for (const ImDrawCmd& command : data->CmdLists[i]->CmdBuffer) {
            if (command.ElemCount > 0 && command.UserCallback == nullptr && command.TexRef._TexData == nullptr && command.TexRef._TexID == handle) return true;
        }
    }
    return false;
}
} // namespace

std::vector<VulkanRenderer::RenderTextureView> VulkanRenderer::planRenderTextures(entt::registry& registry, const VulkanOffscreen& offscreen,
                                                                                  const CameraComponent& presented,
                                                                                  std::span<const CameraComponent> overlays,
                                                                                  const UniformBufferObject& scene, const ImDrawData* drawData,
                                                                                  std::vector<CameraComponent>& shown) {
    std::vector<RenderTextureView> views;
    if (!m_renderTextures) return views;
    std::vector<RenderTextures::Refused> refused;
    const std::vector<RenderTextures::Target> wanted = RenderTextures::Select(registry, &refused);

    std::string summary;
    for (const RenderTextures::Refused& one : refused) {
        summary += (summary.empty() ? "'" : ", '") + one.name + "' (" +
                   (one.why == RenderTextures::Refusal::BadName ? "not a name" : one.why == RenderTextures::Refusal::TooMany ? "too many" : "over the pixel budget") + ")";
    }
    if (summary != m_renderTextureRefusals) {   // said once per change, as the other budgets are
        m_renderTextureRefusals = summary;
        if (!summary.empty()) {
            SUPERSONIC_LOG_WARN("VulkanRenderer") << "Render textures without a picture (they stay black): " << summary << ". At most " << RenderTextures::kMaxTargets
                                                  << " and " << RenderTextures::kMaxPixels << " pixels in all, names of letters, digits, '_', '.' and '-'." << std::endl;
        }
    }

    m_renderTextures->Sync(wanted, offscreen.GetSampleCount(), GetPipelineCache());
    if (wanted.empty()) return views;

    // What shows them this frame: the views on screen, over their layers and inside their frustums.
    std::vector<RenderTextures::SampleView> seen;
    seen.push_back({Frustum::FromMatrix(presented.getProjectionMatrix() * presented.getViewMatrix()), presented.renderLayerMask});
    for (const CameraComponent& overlay : overlays) {
        seen.push_back({Frustum::FromMatrix(overlay.getProjectionMatrix() * overlay.getViewMatrix()), overlay.renderLayerMask});
    }
    std::vector<uint32_t> ids;
    for (const RenderTextures::Target& target : wanted) ids.push_back(m_renderTextures->Find(target.name)->ids.scene);
    const std::vector<bool> sampled = RenderTextures::Sampled(registry, seen, ids);
    // ... and the screen overlay's quads and the UI's commands, which show the composited picture.
    ScreenOverlay* overlay = nullptr;
    if (auto** slot = registry.ctx().find<ScreenOverlay*>()) overlay = *slot;
    const auto onScreen = [&](const RenderTextureTargets::Picture& picture) {
        if (overlay != nullptr) {
            for (const ScreenOverlay::Quad& quad : overlay->Quads()) {
                if (RenderTextures::NameOf(quad.texture) == picture.name) return true;
            }
        }
        return DrawsTexture(drawData, picture.target->GetTextureID());
    };

    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const RenderTextures::Target& target = wanted[i];
        const RenderTextureTargets::Picture& picture = *m_renderTextures->Find(target.name);
        if (target.camera == entt::null || (!sampled[i] && !onScreen(picture))) {
            ++m_renderStats.renderTextureSkipped;
            continue;
        }
        shown.push_back(RenderTextures::View(registry.get<CameraComponent>(target.camera), target, presented));
        if (!RenderTextures::Due(picture.everDrawn, m_absoluteFrame, picture.lastDrawn, target.interval)) {
            ++m_renderStats.renderTextureSkipped;
            continue;
        }
        RenderTextureView view{target.name, shown.back(), {}};
        view.set = prepareOverlayView(CameraViews::kMaxOverlayViews + views.size(), scene, view.camera, picture.width, picture.height);
        views.push_back(std::move(view));
    }
    return views;
}

namespace {

void beginRenderTexture(vk::CommandBuffer cmd, const VulkanOffscreen& target, const std::array<float, 3>& color) {
    std::array<vk::ClearValue, 2> clears{};
    clears[0].color = vk::ClearColorValue{std::array<float, 4>{color[0], color[1], color[2], 1.0f}};
    clears[1].depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
    vk::RenderPassBeginInfo pass{};
    pass.renderPass = target.GetRenderPass();
    pass.framebuffer = target.GetFramebuffer();
    pass.renderArea.extent = vk::Extent2D{target.GetWidth(), target.GetHeight()};
    pass.clearValueCount = static_cast<uint32_t>(clears.size());
    pass.pClearValues = clears.data();
    cmd.beginRenderPass(pass, vk::SubpassContents::eInline);
}

// The composite with the main view's look, so a picture on a surface and the view around it are graded alike, less what belongs to the screen
// (BloomPass::ForRenderTexture).
void compositeRenderTexture(vk::CommandBuffer cmd, VulkanOffscreen& main, VulkanOffscreen& target) {
    BloomPass* own = target.GetBloom();
    BloomPass* look = main.GetBloom();
    if (own != nullptr && look != nullptr) own->SetSettings(BloomPass::ForRenderTexture(look->GetSettings()));
    target.RecordPostProcess(cmd);
}

} // namespace

void VulkanRenderer::clearFreshRenderTextures(vk::CommandBuffer cmd, VulkanOffscreen& main) {
    if (!m_renderTextures) return;
    for (RenderTextureTargets::Picture& picture : m_renderTextures->Pictures()) {
        if (!picture.fresh) continue;
        beginRenderTexture(cmd, *picture.target, {0.0f, 0.0f, 0.0f});
        cmd.endRenderPass();
        compositeRenderTexture(cmd, main, *picture.target);
        picture.fresh = false;
    }
}

void VulkanRenderer::recordRenderTextures(vk::CommandBuffer cmd, entt::registry& registry, VulkanOffscreen& main, const ScenePipelines& pipelines,
                                          const std::vector<RenderTextureView>& views) {
    if (!m_renderTextures || m_renderTextures->Pictures().empty()) return;

    const RenderSettings* settings = registry.ctx().find<RenderSettings>();
    const bool drawSky = settings == nullptr || settings->drawsSky();
    const std::array<float, 3> sceneClear = RenderSettings::SceneClearColor(settings);

    // While a picture is drawn every render texture reads black, so that none samples itself or another.
    struct Hidden {
        TextureRegistry& textures;
        explicit Hidden(TextureRegistry& t) : textures(t) { textures.HideRenderTextures(true); }
        ~Hidden() { textures.HideRenderTextures(false); }
    } hidden(*m_textureRegistry);

    bool first = true;
    for (const RenderTextureView& view : views) {
        RenderTextureTargets::Picture& picture = *m_renderTextures->Find(view.name);
        DebugLabels::Scope label(m_labels, cmd, "Render texture");
        beginRenderTexture(cmd, *picture.target, sceneClear);
        const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(picture.width), static_cast<float>(picture.height), 0.0f, 1.0f};
        const vk::Rect2D scissor{{0, 0}, {picture.width, picture.height}};
        cmd.setViewport(0, 1, &viewport);
        cmd.setScissor(0, 1, &scissor);
        const uint32_t drawnBefore = m_renderStats.drawn;
        // A quarter of the frame's instance records at most, between them.
        RenderSystem::Render(registry, pipelines, drawSky ? m_skyPipeline.get() : nullptr, *m_meshRegistry, *m_textureRegistry, cmd, view.set,
                             Frustum::FromMatrix(view.camera.getProjectionMatrix() * view.camera.getViewMatrix()), view.camera.position, m_renderStats,
                             m_instanceScratch, kMaxInstances / 4, view.camera.renderLayerMask, first);
        first = false;
        cmd.endRenderPass();
        compositeRenderTexture(cmd, main, *picture.target);
        m_textureRegistry->MarkRenderTextureDrawn(view.name);
        ++m_renderStats.renderTextureViews;
        m_renderStats.renderTextureDrawn += m_renderStats.drawn - drawnBefore;
        m_renderStats.renderTexturePixels += picture.width * picture.height;
        picture.everDrawn = true;
        picture.lastDrawn = m_absoluteFrame;
    }
}

void VulkanRenderer::DrawFrame(entt::registry& registry,
                               VulkanOffscreen& offscreen,
                               ImDrawData* drawData,
                               const CameraComponent& camera,
                               std::span<const CameraComponent> overlays) {
    vk::Device device = m_deviceRef.GetDevice();

    // Taken here, before any early return: a request is for THIS frame, and a
    // frame that is not drawn copies nothing rather than handing the request
    // on to a later one.
    const bool captureSwapchain = std::exchange(m_captureArmed, false);

    // Also before any early return, for the same reason: this frame has read nothing yet.
    m_gpuTimings = GpuTimings{};

    const glm::mat4 viewMatrix = camera.getViewMatrix();
    const glm::mat4 projMatrix = camera.getProjectionMatrix();
    const glm::vec3 cameraPosition = camera.position;

    // The world shapes are for THIS frame: the renderer consumes and clears them in the frame it draws (core/WorldShapes.hpp), so
    // that an emitter never cleans up. A frame that returns below, before that pass, was not drawn and drops them here. Left
    // in, they were still there when the next frame appended its own: every line drawn twice (twice the alpha), and for a
    // view that fills the shared ceiling, the next frame's emission refused whole.
    const auto dropWorldShapes = [&registry] {
        if (auto** slot = registry.ctx().find<WorldShapes*>(); slot != nullptr && *slot != nullptr) (*slot)->Clear();
    };

    // The resize flag is checked BEFORE acquiring. Checking it after a
    // successful acquire abandoned the frame with the acquire semaphore left
    // signalled, and the same semaphore was then reused next frame.
    //
    // A present mode that was asked for and not yet built is a rebuild by the same path, for the same reason: the swapchain's
    // images are in use by frames in flight, so it is torn down and rebuilt here, with the device idle, before this frame
    // acquires anything. It is owed only when the preference differs from the one in force (PresentSwitch), so a game that asks
    // for the same mode every frame never reaches this line.
    if (m_windowRef.IsResized() || m_swapchainRef.PreferenceOwed()) {
        RecreateSwapchain();
        dropWorldShapes();
        return;
    }

    // Everything from here to the image fence below is the CPU waiting on the
    // GPU, not doing work. Measured separately because a large number here means
    // the frame has headroom and every CPU-side optimisation is chasing a wait.
    Profiler::Scope waitZone(ProfileZone::FrameWait);

    vk::Result waitResult = device.waitForFences(1, &m_inFlightFences[m_currentFrame], VK_TRUE, UINT64_MAX);
    if (waitResult != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to wait for Vulkan inFlightFence!");
    }

    uint32_t imageIndex = 0;
    VkResult acquireResult = vkAcquireNextImageKHR(
        static_cast<VkDevice>(device),
        static_cast<VkSwapchainKHR>(m_swapchainRef.GetSwapChain()),
        UINT64_MAX,
        static_cast<VkSemaphore>(m_imageAvailableSemaphores[m_currentFrame]),
        VK_NULL_HANDLE,
        &imageIndex);

    if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR) {
        RecreateSwapchain();
        dropWorldShapes();
        return;
    }
#if !SUPERSONIC_WINDOW_GLFW
    // The window went between the last poll and this acquire. The platform's
    // command saying so is already queued; the next poll releases the surface
    // and waits for a new one, so this frame is simply not drawn.
    if (acquireResult == VK_ERROR_SURFACE_LOST_KHR) {
        dropWorldShapes();
        return;
    }
#endif
    if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error("Failed to acquire Vulkan swapchain image!");
    }

    // If the frame that last drew into this image may still be running, wait for it.
    // After the slot's own fence wait above that is only an image taken twice running.
    if (const std::optional<uint32_t> slot = m_imageFrames.SlotToWaitOn(imageIndex)) {
        vk::Result imgWait = device.waitForFences(1, &m_inFlightFences[*slot], VK_TRUE, UINT64_MAX);
        if (imgWait != vk::Result::eSuccess) {
            throw std::runtime_error("Failed to wait for in-flight image fence!");
        }
    }
    waitZone.Stop();

    // The slot's fence, waited for above, is what makes deferred destruction safe: it belongs to the submission
    // MAX_FRAMES_IN_FLIGHT before this one, so everything queued for destruction up to that number is finished with.
    // Queued destroys therefore survive at least two frames, which is as long as a command buffer can still name a handle
    // it recorded.
    //
    // Counted here, once the frame has an image: the number stands for submissions. A frame given up at the acquire must not
    // count, or the next call would collect one submission further than its fence covers (the surface-lost return on Android
    // and iOS does not wait for the device itself).
    ++m_absoluteFrame;
    m_deviceRef.SetFrameNumber(m_absoluteFrame);
    if (m_absoluteFrame > MAX_FRAMES_IN_FLIGHT) {
        m_deviceRef.CollectGarbage(m_absoluteFrame - MAX_FRAMES_IN_FLIGHT);
    }

    // The frame two before this one is finished (the fence this slot waits on is its), so what it stamped into this slot's pool
    // can be read without waiting. A slot nothing was submitted into reads as invalid (GpuTimerRing).
    if (m_gpuTimer) m_gpuTimings = m_gpuTimer->Read(m_currentFrame);

    // Everything that has to be decided before a command can be recorded:
    // lights gathered, cascades fitted, palettes uploaded, uniforms written.
    Profiler::Scope prepareZone(ProfileZone::FramePrepare);

    // Update per-frame scene constants.
    UniformBufferObject ubo{};
    ubo.view = viewMatrix;
    ubo.proj = projMatrix;
    ubo.cameraPosition = glm::vec4(cameraPosition, 1.0f);
    ubo.ambientColor = glm::vec4(0.12f, 0.12f, 0.14f, 1.0f);
    ubo.ambientGround = glm::vec4(0.10f, 0.09f, 0.08f, 1.0f);

    // Fog comes from the scene, like gravity does. Absent means density zero,
    // which the shader treats as no fog at all.
    const auto* rendering = registry.ctx().find<RenderSettings>();
    if (rendering != nullptr) {
        ubo.fogColorAndDensity = ShaderNumbers::Fog(rendering->fogColor, rendering->fogDensity);
        // The mist layer's base and falloff (HK7), zero when there is none. assets/shaders/fog.glsl reads them.
        ubo.fogHeight = FogHeightLanes(rendering->fogBaseHeight, rendering->fogHeightFalloff);
    } else {
        ubo.fogColorAndDensity = glm::vec4(0.0f);
    }
    m_lightScratch.clear();
    const glm::vec3 shadowDirection =
        gatherLights(registry, ubo, m_lightScratch, m_pointShadowCasters, m_spotShadowCasters);

    // ---- Cut the frustum up and post the lights into it ------------------
    //
    // The whole point of the exercise: a fragment should pay for the lights
    // that can reach it, not for every light in the level. Done on the CPU
    // rather than in a compute pass because this engine has no compute pipeline
    // at all, and a few hundred lights against three and a half thousand
    // froxels is work the job system's threads would finish before a dispatch
    // had been recorded.
    // What the scene asked for, loaded once rather than per frame: the
    // convolution behind it is seconds of work, and a scene names the same file
    // every frame it is open.
    {
        static const EnvironmentSettings kDefaults;
        const EnvironmentSettings* stored = registry.ctx().find<EnvironmentSettings>();
        const EnvironmentSettings& settings = stored ? *stored : kDefaults;

        // Slot 0 is the scene-wide environment and reads EnvironmentSettings
        // exactly as it always did. The probe slots above it are filled from
        // the scene's ReflectionProbeComponents. Asked first, then what has
        // finished is applied, then the probes are placed (the choice after
        // every system has run, including the pose pass, which is the last
        // thing to write a renderable's bounds).
        askEnvironmentSlot(0, settings.hdriPath, settings.intensity);
        claimProbeSlots(registry);
        stepEnvironmentLoads();
        placeProbes(registry);
    }

    // z is a BITMASK, one bit per slot, not a count: a count cannot say that
    // slot 1 holds a map and slot 0 does not, which is exactly what a scene with
    // a probe and no scene-wide environment looks like.
    //
    // x still means what it always meant - slot 0 holds a real map - because
    // sky.frag reads it and the sky is the scene-wide environment, not a probe.
    const uint32_t probeMask = m_environmentSlots.Mask();

    ubo.environmentParams = glm::vec4(
        m_environmentSlots.HasMap(0) ? 1.0f : 0.0f,
        static_cast<float>(EnvironmentProbe::kPrefilteredLevels),
        static_cast<float>(probeMask), 0.0f);

    ubo.clusterParams = glm::vec4(static_cast<float>(offscreen.GetWidth()),
                                  static_cast<float>(offscreen.GetHeight()),
                                  camera.nearPlane, camera.farPlane);

    // The surface shaders' time (HK9), as the app advanced it; zero in a scene nobody has run.
    if (const auto* clock = registry.ctx().find<SurfaceClock>()) {
        ubo.surfaceClock = glm::vec4(static_cast<float>(clock->world), static_cast<float>(clock->real), 0.0f, 0.0f);
    }

    const auto directionalCount = static_cast<uint32_t>(ubo.lightCount.y);

    if (!m_lightScratch.empty()) {
        m_lightBuffers[m_currentFrame]->UploadData(
            m_lightScratch.data(), sizeof(GpuLight) * m_lightScratch.size());
    }
    assignClusters(viewMatrix, camera, directionalCount, *m_clusterRangeBuffers[m_currentFrame],
                   *m_lightIndexBuffers[m_currentFrame], m_clusterOverflowReportedFor[0]);

    // Cascades are fitted to the camera, so they need the same camera the scene
    // pass is about to use rather than a fixed box around the origin.
    //
    // The box around the origin is for a frame with NO visible mesh, and it
    // has to be put back explicitly: ComputeSceneBounds writes +-FLT_MAX into
    // both outputs before it looks, and returns false when it found nothing,
    // so the defaults above never survived a call. The cascades were then
    // fitted to corners at FLT_MAX - infinities through the light matrix - and
    // the sky, the particles and the world shapes of a frame with nothing else
    // in it sampled shadows through a matrix of them.
    glm::vec3 sceneMin(-20.0f);
    glm::vec3 sceneMax(20.0f);
    if (!RenderSystem::ComputeSceneBounds(registry, *m_meshRegistry, sceneMin, sceneMax)) {
        sceneMin = glm::vec3(-20.0f);
        sceneMax = glm::vec3(20.0f);
    }

    // How far the sun casts and how the cascades share it are the scene's (RenderSettings); a scene that says nothing has the defaults, which are Build's own.
    const RenderSettings defaultLook;
    const RenderSettings& look = rendering != nullptr ? *rendering : defaultLook;
    // A player's cap (ShadowQualityControl) only ever shortens it.
    const float reach = ShadowSettings::EffectiveDistance(look.shadowDistance, m_shadowDistanceCap);
    const CascadeSetup cascades = ShadowCascades::Build(camera, shadowDirection, sceneMin, sceneMax, m_shadowMap->GetResolution(),
                                                        reach, look.shadowSplitLambda);

    // The camera's far plane caps the reach. At the default that has always happened quietly; a scene that chose its own distance is told, once.
    if (!m_shadowClampReported && look.shadowDistance != defaultLook.shadowDistance && std::isfinite(look.shadowDistance) &&
        look.shadowDistance > camera.farPlane) {
        m_shadowClampReported = true;
        SUPERSONIC_LOG_INFO("VulkanRenderer") << "Sun shadows reach " << camera.farPlane << " units, the camera's far plane, not the "
                                              << look.shadowDistance << " the scene asks for." << std::endl;
    }

    for (uint32_t i = 0; i < kShadowCascadeCount; ++i) {
        ubo.cascadeViewProj[i] = cascades.viewProj[i];
        ubo.cascadeSplits[static_cast<int>(i)] = cascades.splitDepth[i];
        ubo.cascadeTexelWorld[static_cast<int>(i)] = cascades.texelWorldSize[i];
    }

    // Clear the frame's counters FIRST. This assignment used to sit below the
    // palette gather, so skinnedMatrices was written and then immediately
    // zeroed by the reset - the statistics panel reported 0 skinned matrices
    // for every frame the engine has ever rendered, including frames that
    // uploaded a thousand.
    m_renderStats = RenderSystem::Stats{};
    m_renderStats.shadowPasses = ShadowSettings::PassCount(m_shadowBudget);

    // What the camera sees: the draw list is culled by it below, and the palette favours it, with the frame's other cameras, when the skins do
    // not all fit (HK1).
    const Frustum cameraFrustum = Frustum::FromMatrix(projMatrix * viewMatrix);

    // Which mesh each unit with levels of detail is drawn with this frame (HK3), chosen once from the camera: before the palette and both
    // gathers, which read it.
    Lod::Update(registry, glm::vec3(ubo.cameraPosition));

    // HP3: the render textures this frame draws, made and bound before anything asks for a material set, each with view resources of its own as an overlay has.
    // Planned before the palette, which favours what any camera of this frame draws.
    const std::size_t overlayCountAsked = std::min(overlays.size(), CameraViews::kMaxOverlayViews);
    std::vector<CameraComponent> shownCameras;
    const std::vector<RenderTextureView> renderViews = planRenderTextures(registry, offscreen, camera, overlays.first(overlayCountAsked), ubo, drawData, shownCameras);

    // The cameras that draw this frame beside the main one: the overlays (HP2) and those of the pictures something shows (HP3).
    std::vector<AnimationView::Also> otherViews;
    const auto also = [&otherViews](const CameraComponent& other) {
        otherViews.push_back({other.getProjectionMatrix() * other.getViewMatrix(), other.position, other.renderLayerMask});
    };
    std::for_each(overlays.begin(), overlays.begin() + static_cast<std::ptrdiff_t>(overlayCountAsked), also);
    std::for_each(shownCameras.begin(), shownCameras.end(), also);

    // Joint palettes for this frame. Must happen before recording, because the
    // per-draw push constant carries the offset this writes.
    uint32_t skinnedDropped = 0;
    const uint32_t paletteCount = AnimationSystem::GatherPalettes(registry, m_paletteScratch, m_paletteCapacity,
                                                                  &skinnedDropped, &cameraFrustum, camera.renderLayerMask, otherViews);
    if (paletteCount > 0) {
        m_jointPaletteBuffers[m_currentFrame]->UploadData(
            m_paletteScratch.data(), sizeof(glm::mat4) * paletteCount);
    }
    m_renderStats.skinnedMatrices = paletteCount;
    m_renderStats.skinnedDropped = skinnedDropped;

    // Said out loud (HK1): a model with no room in the palette draws in the bind pose, which on screen is a unit that stands frozen
    // while the rest of its crowd walks, and nothing mentioned it. Once per change, like the transforms below.
    if (skinnedDropped != m_paletteOverflowReportedFor) {
        m_paletteOverflowReportedFor = skinnedDropped;
        if (skinnedDropped > 0) {
            SUPERSONIC_LOG_WARN("VulkanRenderer")
                << "The joint palette is full: " << skinnedDropped
                << " skinned model(s) draw in the bind pose this frame and stand still. It holds " << m_paletteCapacity
                << " matrices; a game asks for more with \"SkinPaletteMatrices\" in game.manifest." << std::endl;
        }
    }

    // This frame's texture coordinate transforms. Before recording, like the
    // palettes, because a draw's push constant carries the SLOT and the buffer
    // has to already hold what that slot points at.
    //
    // Uploaded UNCONDITIONALLY, and that is the point: the gather always writes
    // the identity at slot 0, and every draw that never asked for a transform
    // reads it. Skipping the upload when nothing scrolls would leave the shader
    // reading a buffer nobody wrote - undefined even though the answer would
    // have been discarded, and undefined differently on every driver.
    uint32_t uvTransformsDropped = 0;
    MaterialSystem::GatherUvTransforms(
        registry, m_uvTransformScratch, kMaxUvTransforms, &uvTransformsDropped);
    // The atlas cells of textured particles take the slots after the materials' (HK14).
    uint32_t particleCellsDropped =
        RenderSystem::GatherParticleUvTransforms(registry, m_uvTransformScratch, kMaxUvTransforms);
    // And of the effects world (HP9), after them.
    if (EffectsWorld* effects = EffectsWorld::Find(registry)) {
        particleCellsDropped += RenderSystem::GatherParticleUvTransforms(effects->Registry(), m_uvTransformScratch, kMaxUvTransforms);
    }
    uvTransformsDropped += std::min(particleCellsDropped, std::numeric_limits<uint32_t>::max() - uvTransformsDropped);
    const uint32_t uvTransformCount = static_cast<uint32_t>(m_uvTransformScratch.size());

    // Said out loud, which it was not. Running out of slots does not fail - it
    // hands the material the identity, and the identity is the WHOLE texture -
    // so a sprite sheet past the limit draws every cell at once and nothing
    // anywhere mentions it. The froxel list twenty lines up has warned about
    // exactly this shape of exhaustion since it was written, and it is the
    // buffer sixteen times harder to fill.
    //
    // Re-reported when the number CHANGES rather than once ever, matching the
    // froxel warning: a scene that quietly gets worse is the case a one-shot
    // log hides.
    if (uvTransformsDropped != m_uvOverflowReportedFor) {
        m_uvOverflowReportedFor = uvTransformsDropped;
        if (uvTransformsDropped > 0) {
            SUPERSONIC_LOG_WARN("VulkanRenderer")
                << "The texture coordinate transform buffer is full: "
                << uvTransformsDropped
                << " material(s) or particle atlas cell(s) draw untransformed this frame, which for an atlas "
                   "means the whole sheet rather than one cell. Raise "
                   "VulkanRenderer::kMaxUvTransforms, which the twelve-bit slot "
                   "field in Components.hpp bounds at 4096." << std::endl;
        }
    }

    m_uvTransformBuffers[m_currentFrame]->UploadData(
        m_uvTransformScratch.data(), sizeof(UvTransform) * uvTransformCount);

    // This frame's 2D point lights, before recording like the transforms above.
    //
    // UPLOADED UNCONDITIONALLY, count and all, on the same terms: shadeSprite2D
    // reads the count for every 2D sprite fragment, lit or not, so a frame with
    // no light still has to say zero rather than leave last frame's number, or
    // an uninitialised one, in front of the shader.
    uint32_t light2DDropped = 0;
    const uint32_t light2DCount = Light2D::GatherLights2D(
        registry, m_light2DGather, kMaxLights2D, &light2DDropped, &m_light2DEntities);

    // Said once per change, like the froxel list and the transforms. A dropped
    // light fails quietly: some sprite is simply darker than it was authored.
    if (light2DDropped != m_light2DDropReportedFor) {
        m_light2DDropReportedFor = light2DDropped;
        if (light2DDropped > 0) {
            SUPERSONIC_LOG_WARN("VulkanRenderer")
                << "The 2D light buffer is full: " << light2DDropped
                << " Light2DComponent(s) light nothing this frame. Raise kMaxLights2D "
                   "(core/Light2D.hpp) and MAX_LIGHTS_2D in shader.frag together." << std::endl;
        }
    }

    // One contiguous write, header then records, so the count and the array it
    // counts can never come from two different frames. The header carries the
    // frame's specular eye (Light2DEye) beside the count.
    const GpuLight2DHeader light2DHeader = Light2D::MakeHeader(registry, light2DCount);
    m_light2DScratch.resize(sizeof(GpuLight2DHeader) + sizeof(GpuLight2D) * light2DCount);
    std::memcpy(m_light2DScratch.data(), &light2DHeader, sizeof(GpuLight2DHeader));
    if (light2DCount > 0) {
        std::memcpy(m_light2DScratch.data() + sizeof(GpuLight2DHeader), m_light2DGather.data(),
                    sizeof(GpuLight2D) * light2DCount);
    }
    m_light2DBuffers[m_currentFrame]->UploadData(m_light2DScratch.data(), m_light2DScratch.size());

    // The shadows of exactly those lights, in the same order, so a light
    // dropped over the cap takes its strips with it. Uploaded every frame on
    // the same terms as the lights: a frame without a strip still says zero,
    // and then that one word is all it writes.
    uint32_t shadow2DDropped = 0;
    Light2D::GatherShadows2D(registry, m_light2DEntities, m_shadow2DRanges, m_shadow2DGather, kMaxShadows2D,
                             &shadow2DDropped);
    if (shadow2DDropped != m_shadow2DDropReportedFor) {
        m_shadow2DDropReportedFor = shadow2DDropped;
        if (shadow2DDropped > 0) {
            SUPERSONIC_LOG_WARN("VulkanRenderer")
                << "The 2D shadow buffer is full: " << shadow2DDropped
                << " Light2DShadowsComponent strip(s) shadow nothing this frame. Raise kMaxShadows2D "
                   "(core/Light2D.hpp)." << std::endl;
        }
    }
    Light2D::PackShadows2D(registry, m_shadow2DRanges, m_shadow2DGather, m_shadow2DScratch);
    m_shadow2DBuffers[m_currentFrame]->UploadData(m_shadow2DScratch.data(), m_shadow2DScratch.size());

    // Culling frustum for the scene pass. Each cascade carries its own for the
    // depth pass - an object behind the camera can still cast a shadow into
    // view, so culling the depth pass against the camera would make shadows pop
    // in and out.

    m_uniformBuffers[m_currentFrame]->UploadData(&ubo, sizeof(ubo));
    m_lastSceneUniforms = ubo;

    // What this frame sees, for the next frame's pose pass (HS14): published only when a crowd's budget has a level of detail to judge by it.
    if (const AnimationBudget* budget = registry.ctx().find<AnimationBudget>(); budget != nullptr && budget->LevelsOfDetail()) {
        registry.ctx().insert_or_assign<AnimationView>(AnimationView{projMatrix * viewMatrix, glm::vec3(ubo.cameraPosition), std::move(otherViews)});
    }

    // HP2: each view drawn over this one, its own UBO, froxels and set, made before anything binds them.
    const std::size_t overlayCount = overlayCountAsked;
    std::array<vk::DescriptorSet, CameraViews::kMaxOverlayViews> overlaySets{};
    for (std::size_t i = 0; i < overlayCount; ++i) {
        overlaySets[i] = prepareOverlayView(i, ubo, overlays[i], offscreen.GetWidth(), offscreen.GetHeight());
    }

    vk::Result resetFenceRes = device.resetFences(1, &m_inFlightFences[m_currentFrame]);
    if (resetFenceRes != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to reset Vulkan inFlightFence!");
    }

    vk::CommandBuffer cmd = m_commandBuffers[m_currentFrame];
    cmd.reset();

    // Before any pass binds this frame's scene set: whether the frame records a depth prepass, and so what binding 14 reads. The fence was waited
    // on, so the set is free to write.
    const bool wantsSceneDepth = takeSceneDepthRequest(registry);
    prepareSceneDepth(wantsSceneDepth, offscreen.GetWidth(), offscreen.GetHeight());

    // Every depth pass below reads this instead of the registry. Gathered
    // after the palettes, because a skinned caster carries the palette offset
    // this frame's gather just assigned it.
    RenderSystem::GatherShadowCasters(registry, *m_meshRegistry, *m_textureRegistry,
                                      m_shadowCasters);

    // What every pass signature starts from. The joint palette lives here
    // rather than on the casters, and it has to be in: an animating character
    // moves nothing the gather can see - same entity, same transform, same
    // bounds - while its shadow changes every frame.
    uint64_t shadowSeed = 1469598103934665603ull;
    if (paletteCount > 0) {
        shadowSeed = RenderSystem::DigestPalette(shadowSeed, m_paletteScratch.data(), paletteCount);
    }

    // And the texture generation, because a cut-out caster's material set is
    // in the signature as a HANDLE, and handles are recycled: the registry
    // gives a dropped set back to its pool, and the driver may hand the same
    // handle out again for another material. Same handle, same everything
    // else, different holes - a cached pass that looks right and is not. A set
    // is only ever dropped by a call that bumps the generation, so a recycled
    // handle always arrives at a later generation than any signature that saw
    // it before. Costs one re-record of every pass per texture reload.
    const uint64_t textureGeneration = m_textureRegistry->Generation();
    // And what a trim has let go (HU13): it gives a set back with no generation moving, and a recycled handle must not read as the same picture.
    const uint64_t evictions = m_textureRegistry->Evictions() + m_meshRegistry->Evictions();
    shadowSeed = RenderSystem::MixSignature(shadowSeed, &textureGeneration, sizeof(textureGeneration));
    // Only once one has: a run that never trims keeps the signatures it always had.
    if (evictions != 0) shadowSeed = RenderSystem::MixSignature(shadowSeed, &evictions, sizeof(evictions));

    vk::CommandBufferBeginInfo beginInfo{};
    cmd.begin(beginInfo);
    prepareZone.Stop();

    // The six stamps of this frame's timer, between its passes and never inside one (renderer/GpuTimer.hpp). Nothing when the
    // timers are off.
    const auto stamp = [&](GpuTimer::Stamp which) {
        if (m_gpuTimer) m_gpuTimer->WriteStamp(cmd, m_currentFrame, which);
    };
    if (m_gpuTimer) m_gpuTimer->BeginFrame(cmd, m_currentFrame);
    clearFreshRenderTextures(cmd, offscreen);
    // A region name for a capture tool, formatted only when labels are on: with them off (the default) a frame formats nothing,
    // and DebugLabels::Scope never reads the name.
    char labelName[64] = "";

    // Four cascades, six faces for each point-light slot and one for each spot
    // slot: eighteen depth passes at the default budget of two and two. Every one
    // of them walks the registry again, which is what this zone prices.
    Profiler::Scope shadowZone(ProfileZone::ShadowRecord);

    // ---------------------------------------------------------------------
    // PASS 0: Shadow map (depth only, from the light)
    // ---------------------------------------------------------------------
    for (uint32_t cascade = 0; cascade < kShadowCascadeCount; ++cascade) {
        // The cascades are fitted to the camera, so moving the camera changes
        // all four transforms and re-records all four. That is not the cache
        // failing, it is what a cascade is.
        const uint64_t signature = RenderSystem::ShadowPassSignature(
            m_shadowCasters, cascades.viewProj[cascade], cascades.frustum[cascade], shadowSeed);
        if (!m_shadowCache.NeedsRender(cascade, signature)) {
            ++m_renderStats.shadowPassesSkipped;
            continue;
        }

        vk::RenderPassBeginInfo shadowPassInfo{};
        shadowPassInfo.renderPass = m_shadowMap->GetRenderPass();
        shadowPassInfo.framebuffer = m_shadowMap->GetFramebuffer(cascade);
        shadowPassInfo.renderArea.offset = vk::Offset2D{0, 0};
        shadowPassInfo.renderArea.extent = vk::Extent2D{m_shadowMap->GetResolution(),
                                                        m_shadowMap->GetResolution()};

        vk::ClearValue shadowClear{};
        shadowClear.depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
        shadowPassInfo.clearValueCount = 1;
        shadowPassInfo.pClearValues = &shadowClear;

        if (m_labels.CanBracket()) std::snprintf(labelName, sizeof(labelName), "Shadow cascade %u", cascade);
        DebugLabels::Scope cascadeLabel(m_labels, cmd, labelName);
        cmd.beginRenderPass(shadowPassInfo, vk::SubpassContents::eInline);

        const float shadowDim = static_cast<float>(m_shadowMap->GetResolution());
        const vk::Viewport shadowViewport{ 0.0f, 0.0f, shadowDim, shadowDim, 0.0f, 1.0f };
        const vk::Rect2D shadowScissor{{0, 0}, shadowPassInfo.renderArea.extent};
        cmd.setViewport(0, 1, &shadowViewport);
        cmd.setScissor(0, 1, &shadowScissor);

        RenderSystem::RenderDepthOnly(m_shadowCasters, *m_shadowPipeline,
                                      *m_shadowCutoutPipeline,
                                      cmd, m_descriptorSets[m_currentFrame],
                                      cascades.viewProj[cascade],
                                      cascades.frustum[cascade], m_renderStats);

        cmd.endRenderPass();
    }

    // ---------------------------------------------------------------------
    // PASS 0b: Cube shadow maps, six faces per shadow-casting point light
    // ---------------------------------------------------------------------
    //
    // Every map there is is visited, not only the ones a light claimed or the budget allows. An unrendered
    // slot keeps the layout it was created with while its descriptor says it
    // is ready to sample - and since the cubes are one descriptor array, a
    // single untouched one is enough to make the whole array invalid. Clearing
    // it also discards whatever a previous frame left there, which would
    // otherwise be a shadow cast by a light that has stopped casting.
    for (uint32_t slot = 0; slot < m_pointShadowMap->CasterCount(); ++slot) {
        const PointShadowCaster* caster = nullptr;
        for (const PointShadowCaster& candidate : m_pointShadowCasters) {
            if (candidate.slot == slot) { caster = &candidate; break; }
        }

        const auto faceViewProj = caster
            ? PointShadow::BuildFaceViewProj(caster->position, caster->range)
            : std::array<glm::mat4, PointShadow::kFaceCount>{};

        for (uint32_t face = 0; face < PointShadow::kFaceCount; ++face) {
            // An unclaimed slot has no transform of its own, so a zero matrix
            // stands for "nothing here" - and the frustum of a zero matrix
            // admits nothing, so its signature is the empty one. Two frames
            // with the slot unclaimed therefore agree and the clear is not
            // repeated; the frame a light LEAVES the slot does not, and clears
            // away the shadow it was casting.
            const glm::mat4 faceMatrix = caster ? faceViewProj[face] : glm::mat4(0.0f);
            const uint64_t signature = RenderSystem::ShadowPassSignature(
                caster ? m_shadowCasters : kNoCasters, faceMatrix,
                Frustum::FromMatrix(faceMatrix), shadowSeed);

            const std::size_t passIndex =
                kShadowCascadeCount + slot * PointShadow::kFaceCount + face;
            if (!m_shadowCache.NeedsRender(passIndex, signature)) {
                // A map past the budget is not one of the frame's passes: nothing is saved by leaving it.
                if (slot < m_shadowBudget.point) ++m_renderStats.shadowPassesSkipped;
                continue;
            }

            vk::RenderPassBeginInfo facePass{};
            facePass.renderPass = m_pointShadowMap->GetRenderPass();
            facePass.framebuffer = m_pointShadowMap->GetFramebuffer(slot, face);
            facePass.renderArea.offset = vk::Offset2D{0, 0};
            facePass.renderArea.extent = vk::Extent2D{m_pointShadowMap->GetResolution(),
                                                      m_pointShadowMap->GetResolution()};

            vk::ClearValue faceClear{};
            faceClear.depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
            facePass.clearValueCount = 1;
            facePass.pClearValues = &faceClear;

            if (m_labels.CanBracket()) std::snprintf(labelName, sizeof(labelName), "Shadow point slot %u face %u", slot, face);
            DebugLabels::Scope faceLabel(m_labels, cmd, labelName);
            cmd.beginRenderPass(facePass, vk::SubpassContents::eInline);

            const float faceDim = static_cast<float>(m_pointShadowMap->GetResolution());
            const vk::Viewport faceViewport{ 0.0f, 0.0f, faceDim, faceDim, 0.0f, 1.0f };
            const vk::Rect2D faceScissor{{0, 0}, facePass.renderArea.extent};
            cmd.setViewport(0, 1, &faceViewport);
            cmd.setScissor(0, 1, &faceScissor);

            // Culled per face, which is the whole reason for six passes rather
            // than one multiview pass: a face only rasterises what it can see.
            // A slot with no light draws nothing and keeps its clear, which
            // reads as "no occluder anywhere" and therefore as fully lit.
            if (caster) {
                RenderSystem::RenderDepthOnly(m_shadowCasters, *m_shadowPipeline,
                                              *m_shadowCutoutPipeline,
                                              cmd, m_descriptorSets[m_currentFrame],
                                              faceViewProj[face],
                                              Frustum::FromMatrix(faceViewProj[face]),
                                              m_renderStats);
            }

            cmd.endRenderPass();
        }
    }
    // ---------------------------------------------------------------------
    // PASS 0c: Spot light shadow maps, one frustum each
    // ---------------------------------------------------------------------
    // Every layer, for the same reason as the cubes above.
    for (uint32_t slot = 0; slot < m_spotShadowMap->GetLayerCount(); ++slot) {
        const SpotShadowCaster* spot = nullptr;
        for (const SpotShadowCaster& candidate : m_spotShadowCasters) {
            if (candidate.slot == slot) { spot = &candidate; break; }
        }

        const glm::mat4 spotMatrix = spot ? spot->viewProj : glm::mat4(0.0f);
        const uint64_t signature = RenderSystem::ShadowPassSignature(
            spot ? m_shadowCasters : kNoCasters, spotMatrix,
            Frustum::FromMatrix(spotMatrix), shadowSeed);

        const std::size_t passIndex = kShadowCascadeCount +
            PointShadow::kMaxShadowCasters * PointShadow::kFaceCount + slot;
        if (!m_shadowCache.NeedsRender(passIndex, signature)) {
            if (slot < m_shadowBudget.spot) ++m_renderStats.shadowPassesSkipped;
            continue;
        }

        vk::RenderPassBeginInfo spotPass{};
        spotPass.renderPass = m_spotShadowMap->GetRenderPass();
        spotPass.framebuffer = m_spotShadowMap->GetFramebuffer(slot);
        spotPass.renderArea.offset = vk::Offset2D{0, 0};
        spotPass.renderArea.extent = vk::Extent2D{m_spotShadowMap->GetResolution(),
                                                  m_spotShadowMap->GetResolution()};

        vk::ClearValue spotClear{};
        spotClear.depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
        spotPass.clearValueCount = 1;
        spotPass.pClearValues = &spotClear;

        if (m_labels.CanBracket()) std::snprintf(labelName, sizeof(labelName), "Shadow spot slot %u", slot);
        DebugLabels::Scope spotLabel(m_labels, cmd, labelName);
        cmd.beginRenderPass(spotPass, vk::SubpassContents::eInline);

        const float spotDim = static_cast<float>(m_spotShadowMap->GetResolution());
        const vk::Viewport spotViewport{ 0.0f, 0.0f, spotDim, spotDim, 0.0f, 1.0f };
        const vk::Rect2D spotScissor{{0, 0}, spotPass.renderArea.extent};
        cmd.setViewport(0, 1, &spotViewport);
        cmd.setScissor(0, 1, &spotScissor);

        // One frustum, unlike the six a point light needs: a cone only ever
        // looks one way.
        if (spot) {
            RenderSystem::RenderDepthOnly(m_shadowCasters, *m_shadowPipeline,
                                          *m_shadowCutoutPipeline,
                                          cmd, m_descriptorSets[m_currentFrame],
                                          spot->viewProj,
                                          Frustum::FromMatrix(spot->viewProj),
                                          m_renderStats);
        }

        cmd.endRenderPass();
    }

    shadowZone.Stop();
    stamp(GpuTimer::ShadowDone);

    const ScenePipelines pipelines(*m_pipeline, *m_transparentPipeline, *m_additivePipeline, *m_premultipliedPipeline,
                                   *m_biasedPipelines, m_surfaceShaders.get());

    // HP3: the render textures, before the main view's passes, which may sample them; their time counts in the Scene row.
    recordRenderTextures(cmd, registry, offscreen, pipelines, renderViews);

    // The depth prepass, in a frame something asked for the scene's depth and in no other. Before the scene pass, in the same command buffer, so
    // that pass can read what it wrote; its time counts in the Scene row.
    if (wantsSceneDepth) {
        recordDepthPrepass(cmd, registry, cameraFrustum, ubo.proj * ubo.view, camera.renderLayerMask);
    }

    // The scene pass and everything after it: bloom, composite, the editor's
    // UI, and the submit and present that close the frame.
    Profiler::Scope sceneZone(ProfileZone::SceneRecord);

    // ---------------------------------------------------------------------
    // PASS 1: Offscreen 3D scene
    // ---------------------------------------------------------------------
    vk::RenderPassBeginInfo offscreenPassInfo{};
    offscreenPassInfo.renderPass = offscreen.GetRenderPass();
    offscreenPassInfo.framebuffer = offscreen.GetFramebuffer();
    offscreenPassInfo.renderArea.offset = vk::Offset2D{0, 0};
    offscreenPassInfo.renderArea.extent = vk::Extent2D{offscreen.GetWidth(), offscreen.GetHeight()};

    std::array<vk::ClearValue, 2> offscreenClearValues{};
    // Linear, not display-referred. This value now passes through the tone map
    // and the sRGB encode in the composite, so the old 0.02 - which used to be
    // written straight to a UNORM image and shown verbatim - came out at about
    // 0.18 and turned the background from near-black into mid-grey.
    //
    // 0.00023 is the linear radiance that encodes back to 0.02 on screen:
    // pow(x / (1 + x), 1/2.2) == 0.02.
    //
    // A SCENE CAN NOW SAY OTHERWISE, and when it does the sky pass is skipped
    // rather than painted over - so a flat background is one draw call cheaper
    // than a gradient rather than one draw call plus a cover. The value below
    // is what a scene that has not chosen still gets.
    //
    // And a scene whose numbers are display values (SceneEncoding::
    // DisplayEncoded) is cleared to its authored colour as it stands: 0.00023
    // is a radiance, and there is no tone map left to turn it into 0.02.
    // RenderSettings::SceneClearColor holds all three cases in one place.
    const RenderSettings* renderSettings = registry.ctx().find<RenderSettings>();
    const bool drawSky = renderSettings == nullptr || renderSettings->drawsSky();
    const std::array<float, 3> clearColor = RenderSettings::SceneClearColor(renderSettings);

    offscreenClearValues[0].color =
        vk::ClearColorValue{std::array<float, 4>{clearColor[0], clearColor[1], clearColor[2], 1.0f}};
    offscreenClearValues[1].depthStencil = vk::ClearDepthStencilValue{1.0f, 0};

    offscreenPassInfo.clearValueCount = static_cast<uint32_t>(offscreenClearValues.size());
    offscreenPassInfo.pClearValues = offscreenClearValues.data();

    // "Scene" brackets the pass and ends with it; the sky, opaque and blended sub-regions need a hook inside RenderSystem::Render
    // and are left for a second pass.
    std::optional<DebugLabels::Scope> sceneLabel;
    sceneLabel.emplace(m_labels, cmd, "Scene");
    cmd.beginRenderPass(offscreenPassInfo, vk::SubpassContents::eInline);

    const vk::Viewport offscreenViewport{
        0.0f, 0.0f,
        static_cast<float>(offscreen.GetWidth()),
        static_cast<float>(offscreen.GetHeight()),
        0.0f, 1.0f
    };
    const vk::Rect2D offscreenScissor{{0, 0}, offscreenPassInfo.renderArea.extent};
    cmd.setViewport(0, 1, &offscreenViewport);
    cmd.setScissor(0, 1, &offscreenScissor);

    // The sky goes in with the scene rather than after it. It has to be drawn
    // between the opaque and transparent passes, and only RenderSystem knows
    // where the boundary is - see the note on Render.
    // The instance records of a frame are one vector (HP2): the render textures started it when any was drawn.
    RenderSystem::Render(registry, pipelines,
                         drawSky ? m_skyPipeline.get() : nullptr,
                         *m_meshRegistry, *m_textureRegistry,
                         cmd, m_descriptorSets[m_currentFrame],
                         cameraFrustum, glm::vec3(ubo.cameraPosition), m_renderStats,
                         m_instanceScratch, kMaxInstances, camera.renderLayerMask, renderViews.empty());

    // Ground grid last so it blends over the scene it is depth-tested against -
    // and only where there is an editor to want one. It is a construction
    // guide, not part of any level, and a shipped game drew it because the call
    // sat here with nothing in front of it.
    // World-space shapes, after the scene and before the editor's grid.
    //
    // After the scene because they are overlays and blend over what they
    // annotate; before the grid because the grid is a construction guide that
    // belongs on top of everything, including these.
    //
    // Consumed and CLEARED here, which is what makes the API immediate: a
    // caller emits shapes for the frame it is in and never cleans up. Clearing
    // anywhere else would race whatever is still adding.
    if (auto** shapeSlot = registry.ctx().find<WorldShapes*>()) {
        WorldShapes* shapes = *shapeSlot;
        if (shapes != nullptr && !shapes->Empty()) {
            DebugLabels::Scope shapesLabel(m_labels, cmd, "World shapes");
            const std::vector<WorldShapes::Vertex>& tested = shapes->Vertices();
            const std::vector<WorldShapes::Vertex>& overlay = shapes->OverlayVertices();
            constexpr vk::DeviceSize kVertexBytes = sizeof(WorldShapes::Vertex);

            // Made on the first frame that draws a shape, not at start-up.
            // Sized for the shape buffer's own ceiling, so an upload can never
            // overrun it and no reallocation ever happens mid-frame - which is
            // 7 MB of host-visible memory per frame in flight, and a game that
            // draws no shape used to hold both for nothing. The ceiling is ONE
            // over both lists, so both fit: the depth-tested list from byte 0
            // and the overlay list directly after it.
            if (!m_worldShapeBuffers[m_currentFrame]) {
                m_worldShapeBuffers[m_currentFrame] = std::make_unique<VulkanBuffer>(
                    m_deviceRef.GetAllocator(),
                    kVertexBytes * WorldShapes::kMaxVertices,
                    vk::BufferUsageFlagBits::eVertexBuffer,
                    VMA_MEMORY_USAGE_CPU_TO_GPU,
                    VMA_ALLOCATION_CREATE_MAPPED_BIT);
                m_deviceRef.Name(m_worldShapeBuffers[m_currentFrame]->GetBuffer(), "World shape vertices " + std::to_string(m_currentFrame));
            }
            VulkanBuffer& buffer = *m_worldShapeBuffers[m_currentFrame];

            // Through UploadData, which flushes the write: every other
            // per-frame buffer goes that way, and this one was a bare memcpy
            // into the mapping, which is complete only on memory the device
            // keeps coherent - what a desktop driver hands out for CPU_TO_GPU,
            // and not a promise. Each list only when it has something: an
            // upload of nothing is not something to ask a driver.
            const vk::DeviceSize overlayOffset = kVertexBytes * tested.size();
            if (!tested.empty()) buffer.UploadData(tested.data(), kVertexBytes * tested.size(), 0);
            if (!overlay.empty()) buffer.UploadData(overlay.data(), kVertexBytes * overlay.size(), overlayOffset);

            // The depth-tested list first and the overlay list after it, so a line that is meant to show through is not
            // under anything the first drew. Each binds the scene set through its own layout, which is the same layout
            // by construction (WorldShapePipelineOptions) and costs nothing to say twice.
            const auto drawList = [&](const VulkanPipeline& pipeline, size_t count, vk::DeviceSize offset) {
                if (count == 0) return;
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.GetPipeline());
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.GetLayout(),
                                       VulkanPipeline::kSceneSet, 1,
                                       &m_descriptorSets[m_currentFrame], 0, nullptr);
                const vk::Buffer vertexBuffers[] = {buffer.GetBuffer()};
                const vk::DeviceSize offsets[] = {offset};
                cmd.bindVertexBuffers(0, 1, vertexBuffers, offsets);
                cmd.draw(static_cast<uint32_t>(count), 1, 0, 0);
            };
            drawList(*m_worldShapePipeline, tested.size(), 0);
            drawList(*m_worldShapeOverlayPipeline, overlay.size(), overlayOffset);
        }
        if (shapes != nullptr) shapes->Clear();
    }

    if (m_editorOverlays) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, m_gridPipeline->GetPipeline());
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, m_gridPipeline->GetLayout(),
                               VulkanPipeline::kSceneSet, 1, &m_descriptorSets[m_currentFrame],
                               0, nullptr);
        cmd.draw(6, 1, 0, 0);
    }

    // HP2: the views over the camera's own, after the world and what annotates it, which they are drawn over. DepthOnly clears the depth first, so
    // what such a view holds is never cut off by what is in front of it in the world. No sky: the picture behind them is the one already there.
    for (std::size_t i = 0; i < overlayCount; ++i) {
        const CameraComponent& view = overlays[i];
        DebugLabels::Scope viewLabel(m_labels, cmd, "Overlay view");
        if (view.clearMode == CameraClearMode::DepthOnly) {
            vk::ClearAttachment depth{};
            depth.aspectMask = vk::ImageAspectFlagBits::eDepth;
            depth.clearValue.depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
            vk::ClearRect everywhere{};
            everywhere.rect = offscreenScissor;
            everywhere.layerCount = 1;
            cmd.clearAttachments(depth, everywhere);
        }
        cmd.setViewport(0, 1, &offscreenViewport);
        cmd.setScissor(0, 1, &offscreenScissor);
        const uint32_t drawnBefore = m_renderStats.drawn;
        RenderSystem::Render(registry, pipelines, nullptr, *m_meshRegistry, *m_textureRegistry, cmd, overlaySets[i],
                             Frustum::FromMatrix(view.getProjectionMatrix() * view.getViewMatrix()), view.position, m_renderStats,
                             m_instanceScratch, kMaxInstances, view.renderLayerMask, false);
        ++m_renderStats.overlayViews;
        m_renderStats.overlayDrawn += m_renderStats.drawn - drawnBefore;
    }

    // UPLOADED AFTER RECORDING, which is in time and not a race.
    //
    // Recording writes draw COMMANDS; the buffer those commands read is not
    // touched until the GPU executes them, and that cannot happen before this
    // command buffer is submitted - which is after this line. Uploading before
    // Render would be the impossible order: the records do not exist yet.
    //
    // Guarded because a frame that drew nothing still has a valid empty vector,
    // and UploadData with a zero size is not something to ask a driver.
    if (!m_instanceScratch.empty()) {
        m_instanceBuffers[m_currentFrame]->UploadData(
            m_instanceScratch.data(),
            sizeof(PushConstantData) * m_instanceScratch.size());
    }

    cmd.endRenderPass();
    sceneLabel.reset();
    stamp(GpuTimer::SceneDone);

    // Bloom and the tone map, on the same command buffer and after the scene
    // pass has ended. The scene image is linear and floating point until this
    // runs; the chain's output is what the editor actually displays.
    {
        // The chain is bloom (BloomPass::Record) and the composite that follows it, so the region says both.
        DebugLabels::Scope postLabel(m_labels, cmd, "Bloom and composite");
        offscreen.RecordPostProcess(cmd);
    }
    stamp(GpuTimer::PostDone);

    // The screen overlay, over the composited image and in display values
    // (core/ScreenOverlay.hpp). Consumed and CLEARED after the swapchain pass
    // below, as the world shapes are, which is what makes it immediate.
    //
    // Into the picture, as it always was - or on the window, when the placement
    // asks for it and the editor put WindowOverlayCallback after the picture's
    // image in this frame's draw data (SetScreenOverlayPlacement): then the
    // callback records the quads inside the swapchain pass, and the picture gets
    // no overlay pass at all. With no window pipeline nothing is searched for.
    ScreenOverlay* overlay = nullptr;
    if (auto** overlaySlot = registry.ctx().find<ScreenOverlay*>()) overlay = *overlaySlot;
    const bool atWindow = m_windowOverlayPipeline && drawData != nullptr &&
                          FindWindowOverlay(drawData, &VulkanRenderer::WindowOverlayCallback).has_value();
    // What --screenshot's note and the perf line read: quads were handed to the window this frame.
    m_lastOverlayAtWindow = atWindow && overlay != nullptr && !overlay->Empty() && m_screenOverlayPipeline;
    if (overlay != nullptr && !overlay->Empty() && m_screenOverlayPipeline) {
        // Every texture and material set resolved BEFORE any pass opens - the
        // window path's included, which records in the swapchain pass: a first
        // Acquire reads a file and uploads it, which belongs outside a render
        // pass.
        resolveOverlaySets(*overlay);
        if (atWindow) {
            m_windowOverlay = overlay;
            // Where ImGui's coordinates land in the framebuffer, as the backend
            // works it out (its fb_width and fb_height), inside the pass's own
            // render area.
            const vk::Extent2D area = m_swapchainRef.GetExtent();
            const auto pixels = [](float size, float scale, uint32_t limit) {
                const float value = size * scale;
                if (!(value > 0.0f)) return uint32_t{0};
                return value >= static_cast<float>(limit) ? limit : static_cast<uint32_t>(value);
            };
            m_windowOverlayDisplayPos = glm::vec2(drawData->DisplayPos.x, drawData->DisplayPos.y);
            m_windowOverlayFramebufferScale = glm::vec2(drawData->FramebufferScale.x, drawData->FramebufferScale.y);
            m_windowOverlayFramebuffer =
                glm::uvec2(pixels(drawData->DisplaySize.x, drawData->FramebufferScale.x, area.width),
                           pixels(drawData->DisplaySize.y, drawData->FramebufferScale.y, area.height));
        } else {
            DebugLabels::Scope overlayLabel(m_labels, cmd, "Screen overlay");
            offscreen.RecordOverlay(cmd, [&](vk::CommandBuffer pass) {
                recordOverlayQuads(pass, *m_screenOverlayPipeline, *overlay);
            });
        }
    }
    stamp(GpuTimer::OverlayDone);

    // The HUD images a game has changed since the last drawn frame (UIImageStore::Update): copied now, after this slot's fence wait (so its staging buffer is free)
    // and outside any pass, before the one that samples them. Inside the UI zone of [Gpu], which pays for it.
    const UIImageStore::UploadResult uiCopies = m_uiImages->RecordPendingUploads(cmd, m_currentFrame);
    m_renderStats.uiUploadsRecorded = uiCopies.recorded;
    m_renderStats.uiUploadBytes = static_cast<uint32_t>(std::min<vk::DeviceSize>(uiCopies.bytes, std::numeric_limits<uint32_t>::max()));
    m_renderStats.uiUploadsPending = uiCopies.pending;

    // ---------------------------------------------------------------------
    // PASS 2: Swapchain (ImGui)
    // ---------------------------------------------------------------------
    vk::RenderPassBeginInfo swapchainPassInfo{};
    swapchainPassInfo.renderPass = m_renderPass;
    swapchainPassInfo.framebuffer = m_framebuffers[imageIndex];
    swapchainPassInfo.renderArea.offset = vk::Offset2D{0, 0};
    swapchainPassInfo.renderArea.extent = m_swapchainRef.GetExtent();

    vk::ClearValue swapchainClearColor = vk::ClearColorValue{std::array<float, 4>{0.1f, 0.1f, 0.1f, 1.0f}};
    swapchainPassInfo.clearValueCount = 1;
    swapchainPassInfo.pClearValues = &swapchainClearColor;

    std::optional<DebugLabels::Scope> imguiLabel;
    imguiLabel.emplace(m_labels, cmd, "ImGui");
    cmd.beginRenderPass(swapchainPassInfo, vk::SubpassContents::eInline);

    const vk::Viewport swapchainViewport{
        0.0f, 0.0f,
        static_cast<float>(m_swapchainRef.GetExtent().width),
        static_cast<float>(m_swapchainRef.GetExtent().height),
        0.0f, 1.0f
    };
    const vk::Rect2D swapchainScissor{{0, 0}, m_swapchainRef.GetExtent()};
    cmd.setViewport(0, 1, &swapchainViewport);
    cmd.setScissor(0, 1, &swapchainScissor);

    // Once, whatever the overlay's path: the backend's vertex and index buffers
    // are per frame, and a second call in one frame would overwrite the first's.
    // The window path's quads are recorded from inside this call.
    if (drawData) {
        ImGui_ImplVulkan_RenderDrawData(drawData, static_cast<VkCommandBuffer>(cmd));
    }

    cmd.endRenderPass();
    imguiLabel.reset();
    stamp(GpuTimer::UiDone);

    // Drawn by now on either path - or never, where the callback did not run (a
    // picture shown nowhere on the framebuffer) - and cleared on every path, so
    // no frame's quads reach the next.
    m_windowOverlay = nullptr;
    if (overlay != nullptr) overlay->Clear();

    // After the ImGui pass, so every UI component is in it, and before the
    // present, after which the image is not ours to read.
    if (captureSwapchain) recordSwapchainCapture(cmd, imageIndex);

    cmd.end();

    const vk::Semaphore waitSemaphores[] = { m_imageAvailableSemaphores[m_currentFrame] };
    const vk::PipelineStageFlags waitStages[] = { vk::PipelineStageFlagBits::eColorAttachmentOutput };
    const vk::Semaphore signalSemaphores[] = { m_renderFinishedSemaphores[imageIndex] };

    vk::SubmitInfo submitInfo{};
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitStages;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = signalSemaphores;

    vk::Result submitRes = m_deviceRef.GetGraphicsQueue().submit(1, &submitInfo, m_inFlightFences[m_currentFrame]);
    if (submitRes != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to submit command buffer to Vulkan graphics queue!");
    }
    m_imageFrames.Submitted(imageIndex, m_currentFrame);
    // Only now is what this frame stamped worth reading: the commands that write the slot's pool were handed to the queue.
    if (m_gpuTimer) m_gpuTimer->Submitted(m_currentFrame, m_absoluteFrame);

    const vk::SwapchainKHR swapChains[] = { m_swapchainRef.GetSwapChain() };

    vk::PresentInfoKHR presentInfo{};
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = signalSemaphores;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapChains;
    presentInfo.pImageIndices = &imageIndex;

    VkResult presentResult = static_cast<VkResult>(m_deviceRef.GetPresentQueue().presentKHR(&presentInfo));
#if !SUPERSONIC_WINDOW_GLFW
    // SUBOPTIMAL is not a size change here. Android returns it on every
    // present whose pre-transform differs from the display's rotation, which
    // an IDENTITY swapchain on a turned display always does (VulkanSwapchain
    // says why that is the choice) - rebuilt for it, the swapchain would be
    // rebuilt every frame. A real size change arrives as a window resize, and
    // a lost surface as the platform taking the window away.
    if (presentResult == VK_SUBOPTIMAL_KHR || presentResult == VK_ERROR_SURFACE_LOST_KHR) {
        presentResult = VK_SUCCESS;
    }
#endif
    if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR) {
        RecreateSwapchain();
    } else if (presentResult != VK_SUCCESS) {
        throw std::runtime_error("Failed to present Vulkan swapchain image!");
    }

    m_currentFrame = (m_currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
}

void VulkanRenderer::SetGpuTimers(bool enabled) {
    if (enabled == (m_gpuTimer != nullptr)) return;
    if (!enabled) {
        // A pool a frame in flight is still writing is not destroyed.
        m_deviceRef.GetDevice().waitIdle();
        m_gpuTimer.reset();
        m_gpuTimings = GpuTimings{};
        return;
    }
    m_gpuTimer = std::make_unique<GpuTimer>(m_deviceRef, MAX_FRAMES_IN_FLIGHT);
    // Unsupported is no timer at all: nothing is held, nothing is stamped, and the reason is kept for whoever asks.
    if (!m_gpuTimer->Active()) {
        m_gpuTimerUnavailable = m_gpuTimer->Reason();
        m_gpuTimer.reset();
    } else {
        m_gpuTimerUnavailable.clear();
    }
}

const std::string& VulkanRenderer::GpuTimersUnavailableReason() const { return m_gpuTimerUnavailable; }

void VulkanRenderer::SetDebugLabels(bool enabled) {
    // The functions are looked up only on an instance that has the extension (DebugLabels::Load): asked for without it, the
    // answer is no, not a call through a pointer that is not there.
    m_labels = enabled && m_deviceRef.InstanceHasDebugUtils()
                   ? DebugLabels::Load(m_deviceRef.GetInstance(), true)
                   : DebugLabels::Functions{};
}

void VulkanRenderer::resolveOverlaySets(const ScreenOverlay& overlay) {
    // UNORM, not sRGB - `srgb` false. Sampled through an sRGB view the
    // hardware would decode each texel to linear light, and a pass that
    // blends in display values would be back to blending linear ones.
    // Acquire keys the two separately, so the same file used by a world
    // sprite keeps its sRGB copy.
    TextureRegistry& textures = *m_textureRegistry;
    const uint32_t white = textures.GetWhiteTexture();
    m_overlaySets.clear();
    m_overlaySets.reserve(overlay.Quads().size());
    for (const ScreenOverlay::Quad& quad : overlay.Quads()) {
        // HP3: a quad shows a render texture's composited picture, in display values as every quad's texture is.
        const std::string rendered(RenderTextures::NameOf(quad.texture));
        const uint32_t image = RenderTextures::ValidName(rendered) ? textures.RenderTexture(rendered).display
                               : quad.texture.empty()             ? white
                                                                  : textures.Acquire(quad.texture, false, white);
        m_overlaySets.push_back(textures.AcquireMaterialSet(image, textures.GetFlatNormalTexture(),
                                                            textures.GetNeutralOrmTexture(),
                                                            textures.GetBlackTexture(),
                                                            textures.GetWhiteTexture(),
                                                            quad.clampToEdge));
    }
}

void VulkanRenderer::recordOverlayQuads(vk::CommandBuffer cmd, const VulkanPipeline& pipeline,
                                        const ScreenOverlay& overlay) const {
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.GetPipeline());
    vk::DescriptorSet bound{};
    const auto& quads = overlay.Quads();
    for (std::size_t i = 0; i < quads.size() && i < m_overlaySets.size(); ++i) {
        // A null set is a pool already exhausted and logged; the
        // quad is skipped rather than drawn through nothing.
        if (!m_overlaySets[i]) continue;
        if (m_overlaySets[i] != bound) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.GetLayout(),
                                   VulkanPipeline::kMaterialSet, 1, &m_overlaySets[i], 0, nullptr);
            bound = m_overlaySets[i];
        }
        const ScreenOverlay::Quad& quad = quads[i];
        ScreenOverlayPushConstants push{};
        push.rect = glm::vec4(quad.min, quad.max);
        push.uv = glm::vec4(quad.uvMin, quad.uvMax);
        push.color = quad.color;
        push.basis = glm::vec4(quad.basis[0], quad.basis[1]);
        cmd.pushConstants(pipeline.GetLayout(),
                          vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0,
                          sizeof(push), &push);
        cmd.draw(static_cast<uint32_t>(ScreenOverlay::kVerticesPerQuad), 1, 0, 0);
    }
}

void VulkanRenderer::WindowOverlayCallback(const ImDrawList*, const ImDrawCmd* cmd) {
    if (cmd == nullptr) return;
    // The backend's state lives only while ImGui_ImplVulkan_RenderDrawData runs, which is the only time it calls this;
    // anything else finds it null and records nothing.
    const auto* state = static_cast<const ImGui_ImplVulkan_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
    if (state == nullptr || state->CommandBuffer == VK_NULL_HANDLE) return;
    const std::optional<WindowOverlayCall> call = WindowOverlayCallOf(*cmd);
    if (!call || call->renderer == nullptr) return;
    static_cast<VulkanRenderer*>(call->renderer)->recordWindowOverlay(vk::CommandBuffer(state->CommandBuffer), *call);
}

void VulkanRenderer::recordWindowOverlay(vk::CommandBuffer cmd, const WindowOverlayCall& call) {
    // Taken, so a second call in the same draw data draws nothing rather than the HUD twice.
    const ScreenOverlay* overlay = std::exchange(m_windowOverlay, nullptr);
    if (overlay == nullptr || !m_windowOverlayPipeline) return;
    const ScreenOverlay::WindowRect rect = ScreenOverlay::WindowRectFor(
        glm::vec2(call.imageMin[0], call.imageMin[1]), glm::vec2(call.imageMax[0], call.imageMax[1]),
        m_windowOverlayDisplayPos, m_windowOverlayFramebufferScale, m_windowOverlayFramebuffer);
    if (!rect.visible) return;

    // The viewport is the image, so a quad's fractions are fractions of what the
    // player sees; the backend's reset, placed after this callback, sets its own
    // viewport back, and it sets a scissor for every draw of its own.
    const vk::Viewport viewport{rect.offset.x, rect.offset.y, rect.extent.x, rect.extent.y, 0.0f, 1.0f};
    const vk::Rect2D scissor{{rect.scissorOffset.x, rect.scissorOffset.y},
                             {rect.scissorExtent.x, rect.scissorExtent.y}};
    cmd.setViewport(0, 1, &viewport);
    cmd.setScissor(0, 1, &scissor);
    recordOverlayQuads(cmd, *m_windowOverlayPipeline, *overlay);
}

namespace {

// The swapchain formats a capture can be packed from, and in which order.
// False for anything else: a 10-bit or float swapchain is not four bytes a
// pixel, and packing it as though it were would write a PNG of noise.
bool captureOrderFor(vk::Format format, ImagePixels::ChannelOrder& order) {
    switch (format) {
    case vk::Format::eB8G8R8A8Unorm:
    case vk::Format::eB8G8R8A8Srgb:
        order = ImagePixels::ChannelOrder::Bgra;
        return true;
    case vk::Format::eR8G8B8A8Unorm:
    case vk::Format::eR8G8B8A8Srgb:
        order = ImagePixels::ChannelOrder::Rgba;
        return true;
    default:
        return false;
    }
}

} // namespace

void VulkanRenderer::CaptureSwapchainThisFrame() {
    m_captureArmed = true;
    m_captureRecorded = false;
    m_captureFailure.clear();
}

void VulkanRenderer::recordSwapchainCapture(vk::CommandBuffer cmd, uint32_t imageIndex) {
    if (!m_swapchainRef.IsReadable()) {
        m_captureFailure = "this surface does not offer swapchain images that can be copied from";
        return;
    }
    const vk::Format format = m_swapchainRef.GetImageFormat();
    ImagePixels::ChannelOrder order{};
    if (!captureOrderFor(format, order)) {
        m_captureFailure = "the swapchain is " + vk::to_string(format) +
                           ", and only 8-bit RGBA or BGRA can be written as a PNG";
        return;
    }

    const vk::Extent2D extent = m_swapchainRef.GetExtent();
    const vk::DeviceSize bytes = static_cast<vk::DeviceSize>(extent.width) * extent.height * 4;
    if (!m_captureBuffer || m_captureBuffer->GetSize() < bytes) {
        // A frame still in flight may be copying into the old one.
        if (m_captureBuffer) {
            m_deviceRef.DeferDestroy(
                [old = std::shared_ptr<VulkanBuffer>(std::move(m_captureBuffer))]() mutable {
                    old.reset();
                });
        }
        m_captureBuffer = std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(), bytes, vk::BufferUsageFlagBits::eTransferDst,
            VMA_MEMORY_USAGE_CPU_ONLY, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
        m_deviceRef.Name(m_captureBuffer->GetBuffer(), "Window capture");
    }

    const vk::Image image = m_swapchainRef.GetImages()[imageIndex];
    const auto transition = [&](vk::ImageLayout from, vk::ImageLayout to,
                                vk::PipelineStageFlags srcStage, vk::AccessFlags srcAccess,
                                vk::PipelineStageFlags dstStage, vk::AccessFlags dstAccess) {
        vk::ImageMemoryBarrier barrier{};
        barrier.oldLayout = from;
        barrier.newLayout = to;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        barrier.srcAccessMask = srcAccess;
        barrier.dstAccessMask = dstAccess;
        cmd.pipelineBarrier(srcStage, dstStage, {}, 0, nullptr, 0, nullptr, 1, &barrier);
    };

    // The pass left the image in PresentSrc, and its dependency to EXTERNAL
    // (createRenderPass) made the UI's writes visible to transfer reads; this
    // chains from that at the transfer stage.
    transition(vk::ImageLayout::ePresentSrcKHR, vk::ImageLayout::eTransferSrcOptimal,
               vk::PipelineStageFlagBits::eTransfer, {},
               vk::PipelineStageFlagBits::eTransfer, vk::AccessFlagBits::eTransferRead);

    vk::BufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;  // tightly packed
    region.bufferImageHeight = 0;
    region.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.imageOffset = vk::Offset3D{0, 0, 0};
    region.imageExtent = vk::Extent3D{extent.width, extent.height, 1};
    // One buffer serves every capture. A device wait stands between two of them (ReadSwapchainCapture), which is all the
    // specification asks, but the validation layer (1.3.275) can still report the second copy as writing over the first.
    // This says it where the layer reads it.
    vk::BufferMemoryBarrier reuse{};
    reuse.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    reuse.dstAccessMask = vk::AccessFlagBits::eTransferWrite;
    reuse.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    reuse.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    reuse.buffer = m_captureBuffer->GetBuffer();
    reuse.offset = 0;
    reuse.size = VK_WHOLE_SIZE;
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer | vk::PipelineStageFlagBits::eHost,
                        vk::PipelineStageFlagBits::eTransfer, {}, 0, nullptr, 1, &reuse, 0, nullptr);

    cmd.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal,
                          m_captureBuffer->GetBuffer(), 1, &region);

    // Back to PresentSrc for the present, which waits on the frame's semaphore.
    transition(vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::ePresentSrcKHR,
               vk::PipelineStageFlagBits::eTransfer, vk::AccessFlagBits::eTransferRead,
               vk::PipelineStageFlagBits::eBottomOfPipe, {});

    // And the copy visible to the host that maps the buffer once the frame's
    // work is done (ReadSwapchainCapture).
    vk::BufferMemoryBarrier toHost{};
    toHost.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    toHost.dstAccessMask = vk::AccessFlagBits::eHostRead;
    toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toHost.buffer = m_captureBuffer->GetBuffer();
    toHost.offset = 0;
    toHost.size = VK_WHOLE_SIZE;
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost, {},
                        0, nullptr, 1, &toHost, 0, nullptr);

    m_captureRecorded = true;
    m_captureExtent = extent;
    m_captureFormat = format;
}

bool VulkanRenderer::ReadSwapchainCapture(std::vector<uint8_t>& outRgba, uint32_t& outWidth,
                                          uint32_t& outHeight, std::string& outError) {
    if (!m_captureRecorded || !m_captureBuffer) {
        outError = !m_captureFailure.empty()
                       ? m_captureFailure
                       : "the frame asked for was not drawn - the swapchain was being rebuilt - "
                         "so there is no copy of it";
        return false;
    }
    ImagePixels::ChannelOrder order{};
    if (!captureOrderFor(m_captureFormat, order)) {
        outError = "the swapchain format changed under the copy";
        return false;
    }

    // Everything submitted, the frame that copied included, has finished.
    m_deviceRef.GetDevice().waitIdle();

    void* mapped = nullptr;
    m_captureBuffer->Map(&mapped);
    if (!mapped) {
        outError = "could not map the swapchain capture buffer";
        return false;
    }
    // A no-op on coherent memory, which is what VMA usually picks here; on
    // memory that is not, the mapping would otherwise show stale cache lines.
    vmaInvalidateAllocation(m_deviceRef.GetAllocator(), m_captureBuffer->GetAllocation(), 0,
                            VK_WHOLE_SIZE);
    outRgba = ImagePixels::PackOpaqueRgba(static_cast<const uint8_t*>(mapped),
                                          m_captureExtent.width, m_captureExtent.height,
                                          static_cast<std::size_t>(m_captureExtent.width) * 4, order);
    m_captureBuffer->Unmap();

    outWidth = m_captureExtent.width;
    outHeight = m_captureExtent.height;
    if (outRgba.empty()) {
        outError = "the swapchain capture was empty";
        return false;
    }
    return true;
}

} // namespace Supersonic

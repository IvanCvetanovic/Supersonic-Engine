#pragma once

#include <cstdint>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <utility>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <vulkan/vulkan.hpp>
#include <entt/entt.hpp>

#include "renderer/VulkanDevice.hpp"
#include "renderer/DebugLabels.hpp"
#include "renderer/GpuTimer.hpp"
#include "renderer/ImageFrames.hpp"
#include "renderer/VulkanSwapchain.hpp"
#include "renderer/VulkanPipeline.hpp"
#include "renderer/UIImageStore.hpp"
#include "renderer/VulkanBuffer.hpp"
#include "renderer/DepthPrepass.hpp"
#include "renderer/VulkanImage.hpp"
#include "renderer/VulkanOffscreen.hpp"
#include "renderer/RenderTextureTargets.hpp"
#include "core/EnvironmentBake.hpp"
#include "core/JobSystem.hpp"
#include "core/RenderSystem.hpp"
#include "core/ShadowSettings.hpp"
#include "core/CameraViews.hpp"
#include "core/ClusterGrid.hpp"
#include "core/Light2D.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/SkinPalette.hpp"
#include "renderer/ShadowCache.hpp"
#include "renderer/MeshRegistry.hpp"
#include "renderer/TextureRegistry.hpp"
#include "renderer/ShadowMap.hpp"
#include "renderer/EnvironmentProbe.hpp"
#include "renderer/EnvironmentSlots.hpp"
#include "renderer/PointShadowMap.hpp"
#include "renderer/SpotLight.hpp"
#include "renderer/PipelineCache.hpp"
#include "platform/Window.hpp"

struct ImDrawData;
struct ImDrawList;
struct ImDrawCmd;

namespace Supersonic {

class ShadowQualityControl;

struct WindowOverlayCall;

// Records and submits frames. Deliberately knows nothing about the editor:
// the offscreen target and the finished ImGui draw data are handed in, so the
// UI can no longer mutate GPU resource lifetimes mid-recording.
class VulkanRenderer {
public:
    static constexpr int MAX_FRAMES_IN_FLIGHT = 2;

    // Monotonic across the run, unlike m_currentFrame which cycles 0..N-1.
    // Deferred destruction needs to compare frames that are far apart.
    uint64_t m_absoluteFrame{0};

    // How the UI should look, applied at the one instant it can be.
    //
    // The renderer used to call EditorFonts::Load and Theme::ApplyEngineDarkTheme
    // itself, which meant a Vulkan renderer that could not be compiled without
    // the editor's fonts and colour scheme - a packaged game linked the editor's
    // appearance in order to draw a triangle.
    //
    // It arrives as a callback rather than as data because of the timing, which
    // is not negotiable: fonts must be added after the ImGui context exists and
    // BEFORE the Vulkan backend is initialised. Adding one afterwards destroys
    // and re-uploads a font texture the backend may already have recorded into
    // an unsubmitted command buffer. The renderer is the only thing that knows
    // when that moment is; it is not the thing that should know what a font is.
    //
    // The float is the monitor's DPI scale, which the renderer does know,
    // having just asked GLFW which monitor the window landed on. Empty is
    // valid and means ImGui's built-in style.
    using UiStyleCallback = std::function<void(float dpiScale)>;

    // How many joint matrices the palette holds unless a game says otherwise (core/SkinPalette.hpp). Public so that the tests that
    // pack a crowd read the number the renderer uses.
    static constexpr uint32_t kDefaultSkinPaletteMatrices = SkinPalette::kDefaultMatrices;

    // `shadowResolution` 0 is the shadow maps at their default sizes (cascades 2048, point and spot 1024); another number sets
    // all three to it. The second form says each kind's own size (GameRuntime::ResolveShadowMapSizes), and this one is that
    // form with ShadowSettings::Resolve(shadowResolution, 0).
    //
    // `pipelineCachePath` is where the pipeline cache is read from and saved to. The default is relative to the working
    // directory, which is where the editor and every game keep it (cache/ is ignored by git). A process that is not a game,
    // and whose working directory is the repository's (a test), names a file of its own, so that it neither reads a cache a
    // developer's editor wrote for another device nor overwrites it.
    VulkanRenderer(VulkanDevice& device, VulkanSwapchain& swapchain, Window& window,
                   UiStyleCallback styleUi = {}, uint32_t shadowResolution = 0,
                   std::string pipelineCachePath = "cache/pipeline_cache.bin",
                   uint32_t skinPaletteMatrices = kDefaultSkinPaletteMatrices);
    VulkanRenderer(VulkanDevice& device, VulkanSwapchain& swapchain, Window& window, UiStyleCallback styleUi,
                   const ShadowMapSizes& shadowSizes, std::string pipelineCachePath = "cache/pipeline_cache.bin",
                   uint32_t skinPaletteMatrices = kDefaultSkinPaletteMatrices);
    // The same with a budget of lamps that may cast a shadow (GameRuntime::ResolveShadowCasterBudget); the two above are this one with the default, two and two.
    VulkanRenderer(VulkanDevice& device, VulkanSwapchain& swapchain, Window& window, UiStyleCallback styleUi,
                   const ShadowMapSizes& shadowSizes, const ShadowCasterBudget& shadowBudget, std::string pipelineCachePath = "cache/pipeline_cache.bin",
                   uint32_t skinPaletteMatrices = kDefaultSkinPaletteMatrices);
    ~VulkanRenderer();

    // How many point lamps and spot lamps may cast, now.
    ShadowCasterBudget GetShadowCasterBudget() const { return m_shadowBudget; }
    // HK8. Another budget (clamped to the capacity), between frames: the lamps past it stop casting from the next frame. Lowering keeps the maps; raising past what they have
    // room for replaces them (waiting for the GPU, as a new size does), and a device that cannot keeps the old maps and budget, says so, and this is false.
    bool ApplyShadowCasterBudget(const ShadowCasterBudget& budget);

    // What the shadow maps are allocated at, now.
    ShadowMapSizes GetShadowMapSizes() const;

    // HK5 step 4. The maps at other sizes (clamped to 16 to 4096), between frames: the replacements are made first, then the GPU is waited for (a Queue Drain in the
    // profiler), they are swapped in against the same render passes, the three descriptors are written again and every shadow pass is recorded afresh. Sizes the maps have
    // already are nothing at all. A device that cannot make them keeps the old ones, says so in the log, and this is false. (HK8's budget replaces the lamps' maps the same way
    // when it is raised past what they have room for.)
    bool ApplyShadowResolution(const ShadowMapSizes& sizes);
    // What a game asked of its shadows (core/ShadowQualityControl.hpp), taken at the top of a frame: new sizes, the cap on the sun's reach, and the sizes published back.
    void ApplyShadowQuality(ShadowQualityControl& control);
    // What the maps are made as, now (HK8 step 4): the cubes there are and their side, the spot array's layers and their side, the sun's side. Not what was asked for: a budget of 0
    // keeps a minimum-size placeholder. GetShadowMapSizes is the sizes recorded; this is read off the images themselves.
    struct ShadowImageShape {
        uint32_t cubes;
        uint32_t cubeSide;
        uint32_t spotLayers;
        uint32_t spotSide;
        uint32_t cubeDescriptors;   // the elements of the shader's cube array the descriptor writes cover: all of them, whatever the cubes
        uint32_t sunSide;           // the sun's cascade array
    };
    ShadowImageShape GetShadowImageShape() const;
    // The scene block the last recorded frame was handed. test_gpupass reads it: a lane no committed shader reads yet (HK7's) is seen nowhere else.
    const UniformBufferObject& GetLastSceneUniforms() const { return m_lastSceneUniforms; }
    // How many times the maps have been replaced.
    uint64_t ShadowRebuilds() const { return m_shadowRebuilds; }
    // Test seam, not for a game: the next replacement fails after it has made its first map.
    void FailNextShadowRebuildForTest() { m_failNextShadowRebuild = true; }

    // ---- The scene's depth as a texture (HK6 stage B; renderer/SceneDepth.hpp) ----
    //
    // A depth prepass of the opaque surfaces is recorded in a frame something asked for, and in no other. A game asks through the registry
    // (core/SceneDepthControl.hpp); this is the engine's own way to ask, and the same request: it is for the next frame DrawFrame records.
    void RequestSceneDepth() { m_sceneDepthRequested = true; }
    // The size of what the last recorded frame's scene set binding 14 reads: 1x1 is the stand-in. No committed shader reads it yet.
    vk::Extent2D GetSceneDepthExtent() const { return m_sceneDepthExtent; }
    // Test seam, not for a game: recorded after the prepass and before the scene pass, in the frame's command buffer, where a consumer would
    // read. The image is in eDepthStencilReadOnlyOptimal and must be left so.
    void SetAfterSceneDepthForTest(std::function<void(vk::CommandBuffer, vk::Image, uint32_t, uint32_t)> hook) {
        m_afterSceneDepthForTest = std::move(hook);
    }

    VulkanRenderer(const VulkanRenderer&) = delete;
    VulkanRenderer& operator=(const VulkanRenderer&) = delete;

    // Starts an ImGui frame. The caller builds its UI, calls ImGui::Render(),
    // then passes the resulting draw data to DrawFrame.
    void NewImGuiFrame();

    // Takes the camera itself rather than pre-derived matrices: cascade fitting
    // needs the field of view, the aspect ratio and the near/far planes, and
    // recovering those from a projection matrix is a worse idea than passing
    // the thing they came from.
    //
    // HP2: `overlays` are the views drawn over the camera's own, in order, each with its own pose, lens, layer mask and clear mode, as
    // CameraViews::ComposeOverlays makes them (the main camera's pose, the overlay's lens). At most CameraViews::kMaxOverlayViews are drawn.
    // None, which is what every caller without a second camera passes, is the frame there always was.
    void DrawFrame(entt::registry& registry,
                   VulkanOffscreen& offscreen,
                   ImDrawData* drawData,
                   const CameraComponent& camera,
                   std::span<const CameraComponent> overlays = {});

    void RecreateSwapchain();

    // The present mode a game wants (core/PresentChoice.hpp). The swapchain takes the request for its next build, and the next
    // DrawFrame rebuilds it by the path a resize takes: the pre-acquire test is IsResized() || PreferenceOwed(), and the rebuild
    // is RecreateSwapchain, which waits for the GPU and does not draw the frame it happens in. A request equal to the preference
    // in force costs nothing (PresentSwitch), so a game may call this every frame; one that ALTERNATES two preferences every
    // frame would still rebuild every frame and see nothing drawn, and must not. While the window is minimised on the GLFW path
    // the rebuild waits in RecreateSwapchain's event loop until it is restored, as a resize to 0x0 does today.
    void RequestPresentPreference(PresentPreference preference) { m_swapchainRef.SetPresentPreference(preference); }

#if !SUPERSONIC_WINDOW_GLFW
    // The window is being taken away (WindowBackend.hpp): wait for the GPU and
    // destroy everything made from it - framebuffers, swapchain, surface - so
    // nothing is presented to a window that no longer exists. Everything else
    // the renderer holds (pipelines, textures, meshes, the offscreen target)
    // does not belong to the window and survives.
    void ReleaseSurface();

    // A window has come back: a surface from it and a swapchain on that.
    void RestoreSurface();

    // Whether there is a swapchain to draw into right now.
    bool HasSurface() const;
#endif

    vk::RenderPass GetRenderPass() const { return m_renderPass; }
    vk::RenderPass GetOffscreenRenderPass() const { return m_offscreenRenderPass; }
    void SetOffscreenRenderPass(vk::RenderPass pass, vk::SampleCountFlagBits samples);

    // Last frame's culling counters, for the editor's statistics panel.
    const RenderSystem::Stats& GetRenderStats() const { return m_renderStats; }

    // How many of the depth-biased blended pipelines (MaterialComponent::groundBias) have been built: none until a draw
    // asks for one, so a game that sets no groundBias pays for none. At most three, one per blend equation.
    uint32_t GetBiasedPipelineCount() const;

    // The game's own surface shaders (HK9), for RenderSystem::SyncResources to build the ones a scene names; null before the
    // offscreen render pass has been set.
    SurfaceShaders* GetSurfaceShaders() const { return m_surfaceShaders.get(); }

    // ---- GPU pass timers (renderer/GpuTimer.hpp) ----
    //
    // Off until asked (GameManifest::gpuTimers, --gpu-timers): then no query pool exists. Asked for on a device that cannot
    // stamp, they stay off and GpuTimersUnavailableReason says why. The timings of the frame the last DrawFrame read (the frame
    // two before it), or invalid; the pointer is stable for the renderer's life, which is what the app publishes in the context.
    void SetGpuTimers(bool enabled);
    bool GpuTimersActive() const { return m_gpuTimer != nullptr && m_gpuTimer->Active(); }
    const std::string& GpuTimersUnavailableReason() const;
    const GpuTimings& GetGpuTimings() const { return m_gpuTimings; }

    // ---- Capture labels (renderer/DebugLabels.hpp) ----
    //
    // Names for RenderDoc, Nsight and AGI around every pass. Honoured only where the instance has VK_EXT_debug_utils
    // (VulkanDeviceOptions::instanceHasDebugUtils): without it, true is refused and DebugLabelsActive stays false.
    void SetDebugLabels(bool enabled);
    bool DebugLabelsActive() const { return m_labels.CanBracket(); }
    // For a test: record the labels through these functions instead of the instance's (a test counts the begins and the ends and
    // keeps the names, which the validation layers do not check: an unclosed label region is not an error to them, since a
    // region may span command buffers). Not subject to the instance having the extension.
    void UseDebugLabelFunctions(const DebugLabels::Functions& functions) { m_labels = functions; }

    // Whether to draw the parts of the scene pass that exist for an editor and
    // for nothing else - today the infinite ground grid.
    //
    // A packaged game drew it. Not as an option anybody chose, but because the
    // draw sat at the end of the scene pass with nothing in front of it: a
    // shipped title opened on its own level with the editor's construction grid
    // blended over the horizon. Set once at startup from the manifest, because
    // that is when the answer is known and it never changes afterwards.
    void SetEditorOverlaysVisible(bool visible) { m_editorOverlays = visible; }
    bool EditorOverlaysVisible() const { return m_editorOverlays; }

    // The persistent, disk-backed, driver-UUID-validated pipeline cache. Handed
    // out so the editor's offscreen chain can use it too rather than compiling
    // its pipelines from SPIR-V on every viewport resize.
    vk::PipelineCache GetPipelineCache() const;

    // Called between the steps of the renderer's slow start - each pipeline the
    // driver compiles from SPIR-V - so the application can keep its window's
    // messages read while it is built (GameManifest::pumpEventsDuringStartup).
    // The application clears it once the pipelines are built: it captures the
    // application, and startup is over.
    void SetStartupPump(std::function<void()> pump) { m_startupPump = std::move(pump); }

    // The scene pipelines specialised to the sprite path (GameManifest::spritesOnlyScenePipelines). Read when
    // they are built, by SetOffscreenRenderPass: so before it.
    void SetSpritesOnlyScenePipelines(bool spritesOnly) { m_spritesOnlyScene = spritesOnly; }

    // Where the screen overlay may be drawn (GameManifest::screenOverlayPlacement). Anything but Picture builds a second
    // overlay pipeline, against a render pass compatible with the swapchain's, so the quads can be recorded inside the
    // swapchain pass - but only on an 8-bit UNORM swapchain, the one format whose blend is the display-value blend the
    // overlay is drawn with into the picture; any other keeps the picture path, and says so once. Picture, the default,
    // builds nothing and records exactly what the renderer always recorded. Whether a frame uses the window is the draw
    // data's to say: the editor places WindowOverlayCallback after the picture's image when the placement asks for it
    // (EditorLayer::SetWindowOverlayHook), and a frame without that callback draws into the picture.
    void SetScreenOverlayPlacement(ScreenOverlay::Placement placement);
    // Whether the last frame recorded drew the overlay on the window: its picture, which --screenshot reads, then holds
    // no overlay.
    bool LastOverlayAtWindow() const { return m_lastOverlayAtWindow; }

    // The draw callback the editor places for the window path (renderer/WindowOverlay.hpp). Static, because ImGui calls
    // a plain function; the renderer comes in the call it carries. Records the frame's overlay on the command buffer
    // ImGui's backend is recording, inside its pass, then the backend's reset (placed after it) restores ImGui's state.
    static void WindowOverlayCallback(const ImDrawList* list, const ImDrawCmd* cmd);
    // Whether the window path exists now (the hook's `ready`, EditorLayer::SetWindowOverlayHook): the pipeline is built
    // only on a UNORM8 swapchain, and a recreate onto another format drops it.
    static bool WindowOverlayReady(const void* renderer) {
        return renderer != nullptr && static_cast<const VulkanRenderer*>(renderer)->m_windowOverlayPipeline != nullptr;
    }

    // The renderer's transfer/graphics command pool, for one-off work like a
    // screenshot readback.
    vk::CommandPool GetCommandPool() const { return m_commandPool; }

    // ---- Reading back the frame as the window shows it --------------------
    //
    // The offscreen image --screenshot reads holds the scene and nothing the
    // ImGui pass draws over it, which is every UI component. The swapchain
    // image holds both, but only until it is presented, so the copy is
    // recorded into the frame itself: after the ImGui pass, into a host buffer
    // the renderer keeps, the image going PresentSrc -> TransferSrc -> PresentSrc.

    // Whether the swapchain was built readable (VulkanSwapchain::IsReadable).
    bool CanCaptureSwapchain() const { return m_swapchainRef.IsReadable(); }

    // Copy the image the NEXT DrawFrame presents. Consumed by that call: if it
    // returns before recording - a resize, an out-of-date swapchain - nothing
    // was copied, and ReadSwapchainCapture says so rather than handing back an
    // older frame.
    void CaptureSwapchainThisFrame();

    // The last copied frame as tightly packed, opaque RGBA, swizzled from BGRA
    // where the swapchain is. Waits for the device, so the copy has landed.
    // Not consuming: asked twice, it answers twice with the same bytes, which
    // is what lets the last stamped frame and the final capture of a run be
    // identical. False, with a reason, when the last request was not copied or
    // the swapchain's format is not 8-bit RGBA or BGRA.
    bool ReadSwapchainCapture(std::vector<uint8_t>& outRgba, uint32_t& outWidth,
                              uint32_t& outHeight, std::string& outError);

    // Pixels a game owns, as something the UI can draw. Owned here because
    // it holds device resources and needs the renderer's command pool.
    UIImageStore& GetUIImageStore() { return *m_uiImages; }

    MeshRegistry& GetMeshRegistry() { return *m_meshRegistry; }
    TextureRegistry& GetTextureRegistry() { return *m_textureRegistry; }

    // A Radiance file changed on disk (S31): every environment slot built from it is built again by the next frame that draws, from the file as it is
    // then; the scene goes on being lit by the old cubes until the new ones are ready, and keeps them if the file will not read. Answers whether a slot held
    // the file. Cheap, and safe to call from the asset watcher's callback at the top of a frame: it reads no file and touches no GPU object.
    bool InvalidateEnvironment(const std::string& path);

    // How an HDRI or a reflection probe's file becomes its slot's cubes (S21 A2). Synchronous, the default and what every tool and suite has: the frame that
    // first asks does the read and both convolutions, seconds of work inside it. Background: they run in a job (one at a time), the slot goes on holding what
    // it had (a first load is lit by the analytic hemisphere, a change by the previous environment), and a later frame uploads the result, before its command
    // buffer begins. `cacheFolder` is where baked results are kept and read from (core/EnvironmentCache.hpp); empty, no cache. An empty path, "no HDRI", is a
    // black cube at once in both modes. The swap itself still waits the graphics queue for each upload, so it is a short hitch and not nothing.
    enum class EnvironmentLoading { Synchronous, Background };
    void SetEnvironmentLoading(EnvironmentLoading mode, std::filesystem::path cacheFolder = {});

    // For a suite: run by a background bake before it bakes, on the worker, with the flag that says the bake was cancelled. It must return when the flag is set.
    void SetEnvironmentBakeHook(std::function<void(const std::atomic<bool>& cancel)> hook);

    // For a suite: the sizes an environment is baked at, on the frame thread and in a job alike, in place of EnvironmentProbe::BakeSizes(). The convolution's
    // time goes with them.
    void SetEnvironmentBakeSizes(const EnvironmentBake::Sizes& sizes);

    // Whether a slot is waiting for a load to finish, in a job or for its turn.
    bool EnvironmentLoadPending() const;

    // What each slot holds, for a tool or a suite.
    const EnvironmentSlots<VulkanPipeline::kMaxEnvironmentProbes>& GetEnvironmentSlots() const { return m_environmentSlots; }

private:
    // The views with resources of their own beside the main one: HP2's overlays first, then HP3's render textures.
    static constexpr std::size_t kViewSlots = CameraViews::kMaxOverlayViews + RenderTextures::kMaxTargets;

    void createRenderPass();
    void createFramebuffers();
    void createCommandPool();
    void createCommandBuffers();
    void createSyncObjects();
    void destroySyncObjects();
    void createGraphicsPipeline();
    // The depth prepass (HK6): whether this frame records one, taking the request, and the recording of it.
    bool takeSceneDepthRequest(entt::registry& registry);
    void prepareSceneDepth(bool wanted, uint32_t width, uint32_t height);   // binding 14 of this frame's set
    void writeSceneDepthBinding(uint32_t frame, vk::ImageView view, uint64_t generation);   // 0: the stand-in
    // HP2 (see the definitions): the froxels of one view's lens, and an overlay view's resources made ready for this frame.
    void assignClusters(const glm::mat4& viewMatrix, const CameraComponent& camera, uint32_t directionalCount, VulkanBuffer& ranges,
                        VulkanBuffer& indices, uint32_t& overflowReportedFor);
    vk::DescriptorSet prepareOverlayView(std::size_t view, const UniformBufferObject& scene, const CameraComponent& camera, uint32_t width,
                                         uint32_t height);
    void recordDepthPrepass(vk::CommandBuffer commandBuffer, entt::registry& registry, const Frustum& cameraFrustum,
                            const glm::mat4& viewProj,
                            uint32_t layerMask);

    void createUniformBuffers();
    void createDescriptorPool();
    void createDescriptorSets();
    void writeShadowDescriptors();   // bindings 1, 3 and 4 of every scene set: the shadow maps

    // Rewrites ONLY the two environment bindings on the sets that already
    // exist.
    //
    // Not createDescriptorSets again: the pool is sized for exactly one set per
    // frame in flight, so allocating a second round exhausts it - the first
    // scene that named an HDRI died on ErrorOutOfPoolMemory before it drew
    // anything. A descriptor set can be written repeatedly; it just cannot be
    // written while a command buffer using it is still running, which is why
    // this waits for the device first.
    void updateEnvironmentDescriptors();

    // The environment's part of a frame, in this order, all before the command buffer begins: ask for slot 0 (askEnvironmentSlot), give the probes their slots
    // and ask for what they name (claimProbeSlots), apply what a job has finished and start the next (stepEnvironmentLoads), then tell every renderable which
    // slot lights it (placeProbes). Applying before asking would install a result the scene no longer wants.
    //
    // All of it runs from the per-frame uniform update, which is AFTER every system has had its turn - including the pose pass, which is the last thing to
    // write a renderable's bounds. Choosing a probe from bounds that a later system is going to rewrite is a frame-late answer that looks like a flicker.
    void claimProbeSlots(entt::registry& registry);
    void placeProbes(entt::registry& registry);
    // Asks one slot for a file. In synchronous mode, or for an empty path, the slot is built now; in background mode a new request waits for its turn.
    // Either takes a bake made ahead (AssetPrefetch, SceneManager::Prepare) instead of making one; in background mode a request waits for one still running.
    void askEnvironmentSlot(size_t slot, const std::string& path, float intensity);
    void stepEnvironmentLoads();
    // Reads a Radiance file into one environment slot; the time it takes is logged when the slot was marked stale (InvalidateEnvironment).
    bool loadEnvironmentSlot(size_t slot, const std::string& path, float intensity);
    void logReadAgain(size_t slot, const std::string& path, double milliseconds, bool hasMap, bool keeps) const;
    void initImGui();

    UiStyleCallback m_styleUi;

    // Fills the UBO from the scene's lights and returns the light-space matrix
    // used by both the shadow pass and the shadow lookup.
    // A spot light that was given a shadow layer this frame.
    struct SpotShadowCaster {
        glm::mat4 viewProj{1.0f};
        uint32_t slot{0};
    };

    // A point light that was given a cube this frame.
    struct PointShadowCaster {
        glm::vec3 position{0.0f};
        float range{25.0f};
        uint32_t slot{0};
    };

    // Fills the light block and returns the direction the cascades should be
    // fitted to. Point lights that win a cube are appended to outCasters, in
    // slot order.
    glm::vec3 gatherLights(entt::registry& registry, UniformBufferObject& ubo,
                           std::vector<GpuLight>& outLights,
                           std::vector<PointShadowCaster>& outCasters,
                           std::vector<SpotShadowCaster>& outSpots) const;

    void cleanupSwapchain();

    VulkanDevice& m_deviceRef;
    VulkanSwapchain& m_swapchainRef;
    Window& m_windowRef;

    // GPU pass timers: null until SetGpuTimers(true), which is what "no query pool exists" means. The timings are what the last
    // DrawFrame read, reset at the top of every DrawFrame so a frame that returns early does not show the one before it.
    std::unique_ptr<GpuTimer> m_gpuTimer;
    GpuTimings m_gpuTimings;
    std::string m_gpuTimerUnavailable;
    // Capture labels: the label functions, all null while they are off.
    DebugLabels::Functions m_labels;

    // Swapchain Render Pass (ImGui UI Only)
    vk::RenderPass m_renderPass{nullptr};
    std::vector<vk::Framebuffer> m_framebuffers;

    // Render pass the 3D scene pipeline is built against; owned by the
    // offscreen target, cached here so the pipeline can be rebuilt.
    vk::RenderPass m_offscreenRenderPass{nullptr};
    vk::SampleCountFlagBits m_offscreenSamples{vk::SampleCountFlagBits::e1};
    std::unique_ptr<VulkanPipeline> m_pipeline;

    // Same shaders and same layouts, blended and depth-write-off. A second
    // pipeline rather than dynamic state because blend and depthWrite are not
    // dynamic in core Vulkan 1.2 without EXT_extended_dynamic_state3.
    std::unique_ptr<VulkanPipeline> m_transparentPipeline;

    // And the same again, adding rather than mixing, for the surfaces a
    // material marks additive (MaterialComponent::blend).
    std::unique_ptr<VulkanPipeline> m_additivePipeline;

    // And again, compositing a colour already multiplied by its alpha, for the
    // surfaces a material marks premultiplied.
    std::unique_ptr<VulkanPipeline> m_premultipliedPipeline;

    // The three of them again with a depth bias toward the camera, built on first use (ScenePipelines.hpp).
    std::unique_ptr<BiasedPipelines> m_biasedPipelines;

    // A game's own surface shaders (HK9), built as the sync meets them. Kept across a rebuild of the scene pipelines, which
    // rebuilds its pipelines under the same ids.
    std::unique_ptr<SurfaceShaders> m_surfaceShaders;

    // The sky, drawn at the far plane after opaque geometry.
    std::unique_ptr<VulkanPipeline> m_skyPipeline;
    std::unique_ptr<VulkanPipeline> m_gridPipeline;

    // The world-space shape layer: lines drawn in the scene, against its depth.
    //
    // One buffer per frame in flight, for the same reason the uniform buffers
    // are: the GPU is still reading last frame's while this frame is being
    // written, and one shared buffer would be a write into memory a draw is
    // mid-flight over.
    std::unique_ptr<UIImageStore> m_uiImages;

    std::unique_ptr<VulkanPipeline> m_worldShapePipeline;
    // The same pipeline with the depth test off, for WorldShapes' overlay list (WorldShapePipelineOptions builds both).
    std::unique_ptr<VulkanPipeline> m_worldShapeOverlayPipeline;
    std::vector<std::unique_ptr<VulkanBuffer>> m_worldShapeBuffers;

    // The screen overlay (core/ScreenOverlay.hpp): quads drawn into the
    // composited image after the tone map, blended in display values. Built
    // against a render pass of its own that is only COMPATIBLE with the one it
    // draws in, because that one belongs to the offscreen target and is rebuilt
    // with it on every resize.
    vk::RenderPass m_screenOverlayRenderPass{nullptr};
    std::unique_ptr<VulkanPipeline> m_screenOverlayPipeline;

    // Both overlay pipelines are built from these (ScreenOverlayPipelineOptions with the renderer's cache and the
    // device's scene-set choice).
    VulkanPipeline::Options screenOverlayOptions() const;

    // Throws std::logic_error naming the pipeline when it was built with another scene-set choice than the device made
    // (the full set or the compact one, renderer/SceneLimits.hpp). Called after every pipeline the renderer builds: a
    // layout built the wrong way is invisible on a GPU that allows many storage buffers and fails only on the GPU the
    // compact set exists for, which is where nobody is looking.
    void requireDeviceSceneSet(const VulkanPipeline& pipeline, const char* name) const;

    // The overlay's material sets, one per quad, resolved before any pass opens: a texture's first use reads its file
    // and uploads it, which belongs outside a render pass. A member, reused, so the window path can record from them
    // later in the frame and neither path allocates a vector a frame.
    void resolveOverlaySets(const ScreenOverlay& overlay);
    // The quads, in order, with `pipeline`, on a command buffer inside a pass whose viewport is the image's.
    void recordOverlayQuads(vk::CommandBuffer cmd, const VulkanPipeline& pipeline, const ScreenOverlay& overlay) const;
    std::vector<vk::DescriptorSet> m_overlaySets;

    // The window path (SetScreenOverlayPlacement). Its own render pass, as m_screenOverlayRenderPass has one: the
    // swapchain's is destroyed and rebuilt with every swapchain, and a pipeline needs only a compatible pass, so it is
    // built with one that lives as long as it does - rebuilt only if the swapchain's format (or its readability, which
    // adds a dependency to the pass) changes.
    void buildWindowOverlay();
    void destroyWindowOverlay();
    ScreenOverlay::Placement m_overlayPlacement{ScreenOverlay::Placement::Picture};
    vk::RenderPass m_windowOverlayRenderPass{nullptr};
    std::unique_ptr<VulkanPipeline> m_windowOverlayPipeline;
    vk::Format m_windowOverlayFormat{vk::Format::eUndefined};
    bool m_windowOverlayReadable{false};
    bool m_windowOverlayRefusalLogged{false};

    // This frame's window path, set in DrawFrame before ImGui's backend runs and cleared after its pass: the overlay the
    // callback draws (null once drawn, so a second callback draws nothing), and where ImGui's coordinates land in the
    // framebuffer.
    void recordWindowOverlay(vk::CommandBuffer cmd, const WindowOverlayCall& call);
    const ScreenOverlay* m_windowOverlay{nullptr};
    glm::vec2 m_windowOverlayDisplayPos{0.0f};
    glm::vec2 m_windowOverlayFramebufferScale{1.0f};
    glm::uvec2 m_windowOverlayFramebuffer{0u};
    bool m_lastOverlayAtWindow{false};

    // Depth-only pass from the primary directional light.
    std::unique_ptr<ShadowMap> m_shadowMap;
    bool m_shadowClampReported{false};   // the far plane capping a scene's shadow distance is said once
    ShadowMapSizes m_launchShadowSizes;  // what a request of 0 means
    ShadowCasterBudget m_shadowBudget;   // HK8: how many lamps of each kind may cast
    ShadowCasterBudget m_shadowRoom;     // and how many the lamps' maps were last made for (at least the budget)
    ShadowMapSizes m_shadowSizes;        // the sizes stated, which GetShadowMapSizes reports
    // The maps for these sizes and this budget, between frames: see ApplyShadowResolution. False when the device could not make them.
    bool replaceShadowMaps(const ShadowMapSizes& sizes, const ShadowCasterBudget& budget);
    float m_shadowDistanceCap{0.0f};     // ShadowQualityControl's, as last taken
    UniformBufferObject m_lastSceneUniforms{};
    uint64_t m_shadowRebuilds{0};
    bool m_failNextShadowRebuild{false};
    std::unique_ptr<PointShadowMap> m_pointShadowMap;

    // The scene's surroundings, as the two cubemaps a shader lights from.
    // Always present so its descriptor slots are always written; whether the
    // shader looks at them is a flag in the scene block.
    // Slot 0 is the scene-wide environment; the rest are probes. Every slot
    // always holds a valid probe object, because every slot is always written
    // into the descriptor set - reading a descriptor nobody wrote is undefined
    // even inside a branch the shader never takes.
    std::array<std::unique_ptr<EnvironmentProbe>, VulkanPipeline::kMaxEnvironmentProbes>
        m_environments;

    // What each slot was last asked for, so a scene that names the same HDRI
    // every frame is not reconvolved every frame - that integral is the
    // expensive part of the whole feature - and what InvalidateEnvironment marks
    // for building again (S31). Three parallel arrays until then; see EnvironmentSlots.hpp.
    EnvironmentSlots<VulkanPipeline::kMaxEnvironmentProbes> m_environmentSlots;

    // A background load (S21 A2): a slot's request waiting for its turn, and the one job that is running. The job holds copies of everything it reads and a
    // shared flag, never the renderer, so a renderer that goes while it runs only has to set the flag.
    struct EnvironmentRequest {
        uint64_t ticket{0};   // EnvironmentSlots' ticket; 0: nothing waiting
        std::string path;
        float intensity{1.0f};
        std::chrono::steady_clock::time_point asked{};
    };
    struct EnvironmentJob {
        size_t slot{0};
        EnvironmentRequest request;
        std::shared_ptr<std::atomic<bool>> cancel;
        JobResult<EnvironmentBake::Baked> result;
    };
    void submitEnvironmentJob(size_t slot, EnvironmentRequest request);
    void applyEnvironmentJob(EnvironmentJob& job);
    // A finished bake (nullptr: the job failed, and has said so) into its slot.
    void applyEnvironment(size_t slot, const EnvironmentRequest& request, EnvironmentBake::Baked* baked);
    // Writes an adopted bake to the disk cache, in a job, when there is a folder and it did not come from there.
    void keepEnvironmentBake(EnvironmentBake::Baked&& baked);

    EnvironmentLoading m_environmentLoading{EnvironmentLoading::Synchronous};
    std::filesystem::path m_environmentCache;
    EnvironmentBake::Sizes m_environmentSizes{EnvironmentProbe::BakeSizes()};
    std::function<void(const std::atomic<bool>&)> m_environmentBakeHook;
    std::array<EnvironmentRequest, VulkanPipeline::kMaxEnvironmentProbes> m_environmentRequests{};
    std::optional<EnvironmentJob> m_environmentJob;

    // One array image, a layer per shadow-casting spot light.
    std::unique_ptr<ShadowMap> m_spotShadowMap;

    // Rebuilt each frame by gatherLights, consumed by the cube shadow pass.
    mutable std::vector<PointShadowCaster> m_pointShadowCasters;
    mutable std::vector<SpotShadowCaster> m_spotShadowCasters;

    // How many lights the scene had when the over-cap message was last logged,
    // so it is said once per change rather than sixty times a second. Zero
    // means the scene is within the cap and the next overflow should report.
    mutable size_t m_lightCapReportedFor{0};
    std::unique_ptr<PipelineCache> m_pipelineCache;
    std::string m_pipelineCachePath;
    std::function<void()> m_startupPump;
    bool m_spritesOnlyScene{false};
    void pumpStartup() const { if (m_startupPump) m_startupPump(); }

    // Every skinned entity's joint matrices for the frame, back to back. The
    // per-draw push constant holds an index into this rather than the matrices
    // themselves: 128 joints is 8 KB against the 128-byte push constant budget.
    // HK1: a budget the game sets (GameManifest::skinPaletteMatrices), clamped by the device when the renderer is built.
    uint32_t m_paletteCapacity{kDefaultSkinPaletteMatrices};
    std::vector<std::unique_ptr<VulkanBuffer>> m_jointPaletteBuffers;

    // Every texture coordinate transform in the frame, on the same terms and
    // for the same reason: the push constant block is full, so a scrolling or
    // flipbooked material pushes an index here instead of six floats.
    //
    // The ceiling is the twelve bits kUvSlotMask leaves for
    // the index and cannot be raised without moving the index somewhere else.
    // Slot 0 is the identity, so 4095 materials may scroll at once - and a
    // scene where nothing does still uploads that one entry, because a storage
    // buffer descriptor a shader reads has to have been written.
    // How many per-draw records one frame may hold.
    //
    // 128 bytes each, so this is 8 MB per frame in flight. Generous on purpose:
    // the alternative to a comfortable ceiling is a frame that silently stops
    // drawing, and 65,536 drawables is three times the count at which this
    // engine already misses 60 Hz for other reasons.
    static constexpr uint32_t kMaxInstances = 65536;

    static constexpr uint32_t kMaxUvTransforms =
        static_cast<uint32_t>(kUvSlotMask) + 1u;
    std::vector<std::unique_ptr<VulkanBuffer>> m_uvTransformBuffers;

    // Filled by RenderSystem while it records, uploaded before the submit.
    //
    // Recording only WRITES the draw commands; the buffer they read is not
    // touched until the GPU runs them, so filling it after the command buffer
    // is recorded and before it is submitted is in time.
    std::vector<std::unique_ptr<VulkanBuffer>> m_instanceBuffers;
    std::vector<PushConstantData> m_instanceScratch;

    // The clustered light data, one set per frame in flight: every light in
    // the frame, the per-froxel (offset, count) table, and the flat index list
    // that table points into. What used to be a fixed array of eight inside the
    // uniform block.
    std::vector<std::unique_ptr<VulkanBuffer>> m_lightBuffers;
    std::vector<std::unique_ptr<VulkanBuffer>> m_clusterRangeBuffers;
    std::vector<std::unique_ptr<VulkanBuffer>> m_lightIndexBuffers;

    // Rebuilt every frame and kept between them so a scene full of lamps does
    // not allocate three vectors per frame.
    std::vector<GpuLight> m_lightScratch;
    std::vector<ClusterGrid::LocalLight> m_localLightScratch;
    std::vector<uint32_t> m_lightIndexScratch;

    // Said once per change rather than once per frame, like the light cap.
    // One per view of a frame: the camera's own first, then each overlay's (HP2).
    std::array<uint32_t, 1 + kViewSlots> m_clusterOverflowReportedFor{};

    // The same, for the texture coordinate transform buffer. Separate counter
    // because the two run out for unrelated reasons and either one silencing
    // the other is a report nobody sees.
    uint32_t m_uvOverflowReportedFor{0};

    // Every 2D point light in the frame (Light2DComponent), scene binding 12: a
    // 16-byte count and core/Light2D.hpp's records behind it, one buffer per
    // frame in flight, sized at kMaxLights2D. Written EVERY frame, a count of
    // zero included, because shader.frag reads the count for every 2D sprite
    // whether or not anything lights it.
    std::vector<std::unique_ptr<VulkanBuffer>> m_light2DBuffers;
    std::vector<uint8_t> m_light2DScratch;
    std::vector<GpuLight2D> m_light2DGather;
    std::vector<entt::entity> m_light2DEntities;   // the entity of each gathered light

    // How many 2D lights were dropped over the cap when that was last said, so
    // it is said once per change. Zero means within the cap.
    uint32_t m_light2DDropReportedFor{0};

    // The shadows those lights cast (Light2DShadowsComponent), scene binding
    // 13: a 16-byte count, the per-light ranges, the mask and the strips, one
    // buffer per frame in flight, sized at kMaxShadows2D. Written every frame,
    // a count of zero included, like the lights.
    std::vector<std::unique_ptr<VulkanBuffer>> m_shadow2DBuffers;
    std::vector<uint8_t> m_shadow2DScratch;
    std::vector<glm::uvec2> m_shadow2DRanges;
    std::vector<GpuShadow2D> m_shadow2DGather;
    uint32_t m_shadow2DDropReportedFor{0};

    // Reused between frames so the gather does not allocate every frame.
    std::vector<glm::mat4> m_paletteScratch;
    uint32_t m_paletteOverflowReportedFor{0};
    std::vector<UvTransform> m_uvTransformScratch;
    RenderSystem::Stats m_renderStats{};

    // Rebuilt once per frame and read by all eighteen depth passes. A member
    // rather than a local so the storage is reused: it is the same handful of
    // entities every frame, and eighteen passes reading one vector should not
    // also mean one allocation per frame.
    std::vector<RenderSystem::ShadowCaster> m_shadowCasters;

    // True in the editor, false in a packaged game. See SetEditorOverlaysVisible.
    bool m_editorOverlays{true};

    // Which depth passes were recorded last frame and from what, so a pass
    // whose inputs have not changed is not recorded again.
    ShadowCache m_shadowCache;
    std::unique_ptr<VulkanPipeline> m_shadowPipeline;

    // The same depth pass for casters that occlude only where their albedo is
    // opaque. Separate because it needs a fragment stage that discards and a
    // cull mode that keeps both faces - neither of which a crate should pay
    // for, and eighteen depth passes a frame is where paying shows.
    std::unique_ptr<VulkanPipeline> m_shadowCutoutPipeline;

    // The depth prepass (HK6): its images and render pass, the pipeline that writes them (the shadow pass's shaders, culling the back faces as
    // the scene pass does and with no depth bias), this frame's draws, and whether something has asked for the next one.
    std::unique_ptr<DepthPrepass> m_depthPrepass;
    std::unique_ptr<VulkanPipeline> m_depthPrepassPipeline;
    std::vector<RenderSystem::ShadowCaster> m_prepassDraws;
    std::function<void(vk::CommandBuffer, vk::Image, uint32_t, uint32_t)> m_afterSceneDepthForTest;
    bool m_sceneDepthRequested{false};
    // What binding 14 of each frame's scene set holds (0: the stand-in, else the prepass image's count), and the size of what the last
    // recorded frame's holds.
    std::array<uint64_t, MAX_FRAMES_IN_FLIGHT> m_sceneDepthBound{};
    vk::Extent2D m_sceneDepthExtent{1, 1};

    vk::CommandPool m_commandPool{nullptr};
    std::vector<vk::CommandBuffer> m_commandBuffers;

    // imageAvailable + inFlight are per frame-in-flight. renderFinished is per
    // swapchain image: a submit must not re-signal a semaphore whose present
    // wait has not been consumed yet, which two semaphores cannot guarantee
    // across a three-image swapchain.
    std::vector<vk::Semaphore> m_imageAvailableSemaphores;
    std::vector<vk::Semaphore> m_renderFinishedSemaphores;
    std::vector<vk::Fence> m_inFlightFences;
    ImageFrames m_imageFrames{MAX_FRAMES_IN_FLIGHT};

    std::unique_ptr<MeshRegistry> m_meshRegistry;
    std::unique_ptr<TextureRegistry> m_textureRegistry;

    // UBO Buffers (1 per frame in flight)
    std::vector<std::unique_ptr<VulkanBuffer>> m_uniformBuffers;

    // Per-frame scene descriptor sets (UBO + shadow map).
    vk::DescriptorPool m_descriptorPool{nullptr};
    std::vector<vk::DescriptorSet> m_descriptorSets;

    // HP2: what one overlay view of a frame in flight owns beside what it shares with the main view: its UBO, its froxel ranges and light indices (its lens cuts its
    // own grid) and its scene set. Made the first frame an overlay of that index is drawn, in a pool of their own.
    struct OverlayViewResources {
        std::unique_ptr<VulkanBuffer> uniform;
        std::unique_ptr<VulkanBuffer> clusterRanges;
        std::unique_ptr<VulkanBuffer> lightIndices;
        vk::DescriptorSet set{};
    };
    vk::DescriptorPool m_overlayPool{nullptr};
    std::array<std::array<OverlayViewResources, kViewSlots>, MAX_FRAMES_IN_FLIGHT> m_overlayViews{};

    // HP3: the render textures (core/RenderTextures.hpp), made with the texture registry. A view is one of them drawn this frame.
    struct RenderTextureView {
        std::string name;
        CameraComponent camera;
        vk::DescriptorSet set{};
    };
    std::unique_ptr<RenderTextureTargets> m_renderTextures;
    std::string m_renderTextureRefusals;
    // Makes and sizes the pictures, and picks the ones this frame draws: those something shows whose interval has come. The cameras of those shown, drawn this frame
    // or not, are added to `shown`.
    std::vector<RenderTextureView> planRenderTextures(entt::registry& registry, const VulkanOffscreen& offscreen, const CameraComponent& presented,
                                                      std::span<const CameraComponent> overlays, const UniformBufferObject& scene,
                                                      const ImDrawData* drawData, std::vector<CameraComponent>& shown);
    // Clears every picture made since the last recorded frame to black, so that no sampler ever meets an undefined image. Recorded before the shadow passes, which
    // sample a cut-out surface's albedo, and before the pictures are drawn.
    void clearFreshRenderTextures(vk::CommandBuffer cmd, VulkanOffscreen& main);
    // Draws them, each in its own passes.
    void recordRenderTextures(vk::CommandBuffer cmd, entt::registry& registry, VulkanOffscreen& main, const ScenePipelines& pipelines,
                              const std::vector<RenderTextureView>& views);

    // ImGui Dedicated Descriptor Pool
    vk::DescriptorPool m_imguiPool{nullptr};

    uint32_t m_currentFrame{0};

    // The swapchain readback (CaptureSwapchainThisFrame). Armed by the caller,
    // taken by the next DrawFrame; `recorded` is true once a copy has been
    // submitted, with the size and format it was taken at.
    void recordSwapchainCapture(vk::CommandBuffer cmd, uint32_t imageIndex);
    bool m_captureArmed{false};
    bool m_captureRecorded{false};
    std::string m_captureFailure;
    vk::Extent2D m_captureExtent{0, 0};
    vk::Format m_captureFormat{vk::Format::eUndefined};
    std::unique_ptr<VulkanBuffer> m_captureBuffer;
};

} // namespace Supersonic

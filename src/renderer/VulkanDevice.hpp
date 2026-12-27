#pragma once

#include <functional>

#include <optional>
#include <vector>
#include <set>
#include <string>
#include <utility>

#include <vulkan/vulkan.hpp>
#include <vk_mem_alloc.h>

#include "core/ResourceLedger.hpp"

#include "platform/Window.hpp"
#include "renderer/SceneLimits.hpp"

namespace Supersonic {

struct QueueFamilyIndices {
    std::optional<uint32_t> graphicsFamily;
    std::optional<uint32_t> presentFamily;

    bool isComplete() const {
        return graphicsFamily.has_value() && presentFamily.has_value();
    }
};

// What a game and a run ask of the device selection (GameManifest and
// LaunchOptions, through SupersonicApp).
struct VulkanDeviceOptions {
    // The lowest Vulkan 1.x minor a GPU may report (GameRuntime::ResolveVulkanMinor):
    // 2, the default, is Vulkan 1.2; 1 also takes 1.1 and 0 any.
    uint32_t minimumMinor{2};
    // A GPU short of the full scene set may take the compact one (GameManifest::compactSceneForOldGpus).
    bool compactSceneAllowed{false};
    // --compact-scene: take the compact set where the GPU covers it.
    bool compactSceneAsked{false};
    // The instance was created with VK_EXT_debug_utils (VulkanContext::HasDebugUtils), which the renderer's capture labels need
    // and cannot find out for itself. Not an ask of the selection: the device is where the instance's capabilities are handed on.
    bool instanceHasDebugUtils{false};
};

struct SwapChainSupportDetails {
    vk::SurfaceCapabilitiesKHR capabilities;
    std::vector<vk::SurfaceFormatKHR> formats;
    std::vector<vk::PresentModeKHR> presentModes;
};

class VulkanDevice {
public:
    // The version the instance asks for where the system offers it, and what a
    // physical device must report unless the game asks for less (the
    // constructor's minimumMinor). VMA is given the lower of the selected
    // device's version and the instance's, capped at this.
    static constexpr uint32_t kRequiredApiVersion = VK_API_VERSION_1_2;

    // `instanceApiVersion` is what the instance was created for (VulkanContext::GetApiVersion).
    VulkanDevice(vk::Instance instance, uint32_t instanceApiVersion, Window& window, const VulkanDeviceOptions& options = {});
    ~VulkanDevice();

    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;

    vk::Instance GetInstance() const { return m_instance; }
    // The version the instance was created for.
    uint32_t GetInstanceApiVersion() const { return m_instanceApiVersion; }
    // The instance has VK_EXT_debug_utils (VulkanDeviceOptions::instanceHasDebugUtils).
    bool InstanceHasDebugUtils() const { return m_options.instanceHasDebugUtils; }

    // The name a capture tool (RenderDoc, Nsight, AGI) lists an image or a buffer under, beside the pass labels
    // (renderer/DebugLabels.hpp). Given where the instance has VK_EXT_debug_utils, nothing otherwise.
    template <typename Handle>
    void Name(Handle handle, const std::string& name) const {
        nameObject(Handle::objectType, reinterpret_cast<uint64_t>(static_cast<typename Handle::CType>(handle)), name);
    }
    // In place of the loader's function, for a suite that records the names; returns the one that was there.
    PFN_vkSetDebugUtilsObjectNameEXT UseObjectNameFunction(PFN_vkSetDebugUtilsObjectNameEXT function) {
        return std::exchange(m_setObjectName, function);
    }
    // The scene pipelines are to be built with the compact set (renderer/SceneLimits.hpp).
    bool UsesCompactSceneSet() const { return m_compactSceneSet; }
    vk::SurfaceKHR GetSurface() const { return m_surface; }
    vk::PhysicalDevice GetPhysicalDevice() const { return m_physicalDevice; }

    // What the physical device reported, so callers can ask before using an
    // optional capability rather than assuming it.
    const vk::PhysicalDeviceFeatures& GetFeatures() const { return m_features; }

    // ---- Deferred destruction -------------------------------------------
    //
    // A GPU resource cannot be destroyed the moment nothing in the scene refers
    // to it: a command buffer submitted one or two frames ago may still name it,
    // and the driver is still reading it. Destroying it there is a
    // use-after-free that no validation layer necessarily catches, because the
    // handle was legal when it was recorded.
    //
    // Both registries were write-once precisely so this problem never arose -
    // nothing was ever freed, and they grew for the lifetime of the process.
    // Anything that wants to reload a texture or drop a mission's terrain needs
    // this first.
    //
    // Deleters run once the frame they were queued on is provably complete,
    // which the renderer establishes by having waited on that frame's fence.
    void DeferDestroy(std::function<void()> deleter);

    // Called by the renderer once per frame with the number of the newest frame
    // whose fence has been waited on. Everything queued at or before it is safe.
    void CollectGarbage(uint64_t completedFrame);

    void SetFrameNumber(uint64_t frame) { m_frameNumber = frame; }
    uint64_t FrameNumber() const { return m_frameNumber; }

    // Runs every pending deleter regardless of frame. Only safe after a
    // waitIdle; used at shutdown.
    void FlushDeferredDestroys();

    size_t PendingDestroyCount() const { return m_pendingDestroys.size(); }

    bool SupportsAnisotropy() const { return m_features.samplerAnisotropy == VK_TRUE; }

    // Clamped to the device's limit. Requesting more than maxSamplerAnisotropy
    // is invalid usage, not a request the driver quietly rounds down.
    float MaxAnisotropy() const {
        const float limit = m_physicalDevice.getProperties().limits.maxSamplerAnisotropy;
        return limit < 16.0f ? limit : 16.0f;
    }
    vk::Device GetDevice() const { return m_device; }

    // Highest sample count supported for BOTH colour and depth, capped at the
    // requested maximum. Both limits matter: a device can advertise more colour
    // samples than depth, and a mismatched pair is an invalid framebuffer.
    vk::SampleCountFlagBits GetMaxUsableSampleCount(
        vk::SampleCountFlagBits cap = vk::SampleCountFlagBits::e4) const;
    vk::Queue GetGraphicsQueue() const { return m_graphicsQueue; }
    vk::Queue GetPresentQueue() const { return m_presentQueue; }
    QueueFamilyIndices GetQueueFamilyIndices() const { return m_queueFamilyIndices; }

    // Whether the graphics queue can write timestamps, and what they are worth (renderer/GpuTimer.hpp). `validBits` is the
    // queue family's timestampValidBits, `periodNs` the device's timestampPeriod. Unsupported when the family has no valid bits
    // or the device does not give timestamps on every graphics and compute queue (timestampComputeAndGraphics); `reason` says
    // which, in words for one log line.
    struct TimestampSupport {
        bool supported{false};
        uint32_t validBits{0};
        float periodNs{0.0f};
        std::string reason;
    };
    TimestampSupport GetTimestampSupport() const;
    VmaAllocator GetAllocator() const { return m_allocator; }

    // What is allocated in each memory heap, and what the driver says may be (HU13). Read on demand: it asks the driver afresh.
    MemoryFigures MemoryHeaps() const;
    // Whether VK_EXT_memory_budget was enabled, so the figures above are the driver's.
    bool HasMemoryBudget() const { return m_memoryBudget; }

    SwapChainSupportDetails QuerySwapChainSupport() const { return querySwapChainSupport(m_physicalDevice); }
    QueueFamilyIndices FindQueueFamilies() const { return findQueueFamilies(m_physicalDevice); }

    vk::Format FindSupportedFormat(
        const std::vector<vk::Format>& candidates,
        vk::ImageTiling tiling,
        vk::FormatFeatureFlags features
    ) const;
    vk::Format FindDepthFormat() const;

#if !SUPERSONIC_WINDOW_GLFW
    // A borrowed window (WindowBackend.hpp) can be taken away while the app
    // runs - Android destroys it whenever the app leaves the screen - and every
    // surface made from it must go first. The device itself survives: the
    // physical device, queues and allocations do not belong to the window, and
    // the next window's surface is made on the same device when it arrives.
    void DestroySurface();
    void RecreateSurface(Window& window);
#endif

private:
    void createSurface(Window& window);
    // What the destructor does, also run when the constructor throws after the
    // surface exists (a throwing constructor skips the destructor, and an
    // instance destroyed with a live surface is a validation error).
    void release();
    void pickPhysicalDevice();
    void createLogicalDevice();
    void initVMA();

    bool isDeviceSuitable(vk::PhysicalDevice device);
    SceneSetChoice chooseSceneSet(const vk::PhysicalDeviceProperties& properties) const;
    // Notes why a GPU was passed over, for the message of the throw when none is
    // left: "Adreno (TM) 619: reports Vulkan 1.1, the game needs 1.2 or newer. ".
    void rejectDevice(const char* name, const std::string& reason);
    bool checkDeviceExtensionSupport(vk::PhysicalDevice device);
    QueueFamilyIndices findQueueFamilies(vk::PhysicalDevice device) const;
    SwapChainSupportDetails querySwapChainSupport(vk::PhysicalDevice device) const;

    // What was asked, what a GPU must report (kRequiredApiVersion, or less when
    // the game asked), the scene set of the GPU taken, and the reasons GPUs were
    // passed over.
    VulkanDeviceOptions m_options{};
    uint32_t m_instanceApiVersion{kRequiredApiVersion};
    uint32_t m_requiredApiVersion{kRequiredApiVersion};
    bool m_compactSceneSet{false};
    bool m_memoryBudget{false};
    std::string m_rejections;

    vk::Instance m_instance{nullptr};
    vk::SurfaceKHR m_surface{nullptr};
    vk::PhysicalDevice m_physicalDevice{nullptr};
    vk::PhysicalDeviceFeatures m_features{};

    struct PendingDestroy {
        uint64_t frame{0};
        std::function<void()> deleter;
    };
    std::vector<PendingDestroy> m_pendingDestroys;
    uint64_t m_frameNumber{0};
    vk::Device m_device{nullptr};

    vk::Queue m_graphicsQueue{nullptr};
    vk::Queue m_presentQueue{nullptr};
    QueueFamilyIndices m_queueFamilyIndices;

    VmaAllocator m_allocator{VK_NULL_HANDLE};

    void nameObject(vk::ObjectType type, uint64_t handle, const std::string& name) const;
    PFN_vkSetDebugUtilsObjectNameEXT m_setObjectName{nullptr};

    const std::vector<const char*> m_deviceExtensions = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME
    };
};

} // namespace Supersonic

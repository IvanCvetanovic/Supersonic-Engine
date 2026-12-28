#include "renderer/VulkanDevice.hpp"
#include "core/GameRuntime.hpp"
#include "core/Log.hpp"
#include "renderer/DebugLabels.hpp"
#include "renderer/DeviceChoice.hpp"
#include "renderer/SceneLimits.hpp"

#include <array>
#include <iostream>
#include <set>
#include <stdexcept>
#include <cstring>

namespace Supersonic {

// The same value, spelled two ways: the allocator is given VK_MAKE_API_VERSION(0, 1, minor, 0).
static_assert(VK_MAKE_API_VERSION(0, 1, 2, 0) == VK_API_VERSION_1_2, "the allocator's 1.2 is the engine's");

VulkanDevice::VulkanDevice(vk::Instance instance, uint32_t instanceApiVersion, Window& window, const VulkanDeviceOptions& options)
    : m_options(options),
      m_instanceApiVersion(instanceApiVersion),
      m_requiredApiVersion(VK_MAKE_API_VERSION(0, 1, options.minimumMinor > 2u ? 2u : options.minimumMinor, 0)),
      m_instance(instance) {
    if (!m_instance) {
        throw std::runtime_error("Cannot create VulkanDevice with null Vulkan Instance!");
    }

    createSurface(window);
    try {
        pickPhysicalDevice();
        createLogicalDevice();
        initVMA();
    } catch (...) {
        release();
        throw;
    }
    m_setObjectName = DebugLabels::Load(m_instance, m_options.instanceHasDebugUtils).setObjectName;
}

void VulkanDevice::nameObject(vk::ObjectType type, uint64_t handle, const std::string& name) const {
    if (m_setObjectName == nullptr || handle == 0 || !m_device) return;
    VkDebugUtilsObjectNameInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    info.objectType = static_cast<VkObjectType>(type);
    info.objectHandle = handle;
    info.pObjectName = name.c_str();
    m_setObjectName(static_cast<VkDevice>(m_device), &info);
}

VulkanDevice::~VulkanDevice() {
    release();
}

void VulkanDevice::release() {
    if (m_allocator != VK_NULL_HANDLE) {
        vmaDestroyAllocator(m_allocator);
        m_allocator = VK_NULL_HANDLE;
    }

    if (m_device) {
        m_device.destroy();
        m_device = nullptr;
    }

    if (m_surface && m_instance) {
        m_instance.destroySurfaceKHR(m_surface);
        m_surface = nullptr;
    }
}

void VulkanDevice::createSurface(Window& window) {
#if SUPERSONIC_WINDOW_GLFW
    VkSurfaceKHR rawSurface = VK_NULL_HANDLE;
    VkResult result = glfwCreateWindowSurface(
        static_cast<VkInstance>(m_instance),
        window.GetNativeWindow(),
        nullptr,
        &rawSurface
    );

    if (result != VK_SUCCESS) {
        throw std::runtime_error("Failed to create GLFW window surface! VkResult: " + std::to_string(static_cast<int>(result)));
    }
#else
    VkSurfaceKHR rawSurface = VK_NULL_HANDLE;
    const VkResult result = window.CreateSurface(static_cast<VkInstance>(m_instance), &rawSurface);
    if (result != VK_SUCCESS) {
        throw std::runtime_error("Failed to create the native window surface! VkResult: " + std::to_string(static_cast<int>(result)));
    }
#endif

    // Constructed, not assigned: on a 32-bit build a VkSurfaceKHR is a uint64_t,
    // and vulkan.hpp makes the conversion from it explicit there.
    m_surface = vk::SurfaceKHR(rawSurface);
    SUPERSONIC_LOG_INFO("VulkanDevice") << "Vulkan Window Surface created successfully." << std::endl;
}

#if !SUPERSONIC_WINDOW_GLFW
void VulkanDevice::DestroySurface() {
    if (m_surface && m_instance) {
        m_instance.destroySurfaceKHR(m_surface);
        m_surface = nullptr;
        SUPERSONIC_LOG_INFO("VulkanDevice") << "Window surface released with its window.";
    }
}

void VulkanDevice::RecreateSurface(Window& window) {
    DestroySurface();
    createSurface(window);

    // The queue chosen to present was chosen for the FIRST surface. Every
    // Android device presents from its graphics queue, but a device that
    // stopped presenting to the new one should say so here rather than fail at
    // the first vkQueuePresentKHR with a message about something else.
    const vk::Bool32 presentable = m_physicalDevice.getSurfaceSupportKHR(
        m_queueFamilyIndices.presentFamily.value(), m_surface);
    if (!presentable) {
        SUPERSONIC_LOG_ERROR("VulkanDevice") << "The present queue cannot present to the new window's surface.";
    }
}
#endif

void VulkanDevice::pickPhysicalDevice() {
    std::vector<vk::PhysicalDevice> devices = m_instance.enumeratePhysicalDevices();
    if (devices.empty()) {
        throw std::runtime_error("Failed to find GPUs with Vulkan support!");
    }

    vk::PhysicalDevice selectedGPU = nullptr;
    bool foundDiscreteGPU = false;
    std::vector<DeviceCandidate> candidates;

    // Before any of them is asked anything else: the first line a log from a phone must hold about its
    // graphics, and the last one if the driver dies in the questions that follow.
    for (const auto& device : devices) {
        const vk::PhysicalDeviceProperties offered = device.getProperties();
        SUPERSONIC_LOG_INFO("VulkanDevice") << "GPU offered: " << offered.deviceName << ", Vulkan "
                  << VK_API_VERSION_MAJOR(offered.apiVersion) << "." << VK_API_VERSION_MINOR(offered.apiVersion) << "."
                  << VK_API_VERSION_PATCH(offered.apiVersion) << ", vendor 0x" << std::hex << offered.vendorID
                  << ", device 0x" << offered.deviceID << ", driver 0x" << offered.driverVersion << std::dec
                  << std::endl;
    }

    // Chosen in renderer/DeviceChoice.hpp: hardware first, then 1.2 or newer, then discrete.
    for (const auto& device : devices) {
        DeviceCandidate candidate;
        candidate.suitable = isDeviceSuitable(device);
        const vk::PhysicalDeviceProperties properties = device.getProperties();
        candidate.discrete = properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
        candidate.meetsDefaultVersion = properties.apiVersion >= kRequiredApiVersion;
        candidate.software = properties.deviceType == vk::PhysicalDeviceType::eCpu;
        candidates.push_back(candidate);
    }
    const int chosen = ChooseDevice(candidates);
    if (chosen >= 0) {
        selectedGPU = devices[static_cast<size_t>(chosen)];
        foundDiscreteGPU = candidates[static_cast<size_t>(chosen)].discrete;
    }

    if (!selectedGPU) {
        // With the reasons: this is the message a player on a phone is shown, and
        // "no suitable GPU" alone cannot say that the phone's was one version short.
        std::string reasons = m_rejections;
        while (!reasons.empty() && reasons.back() == ' ') reasons.pop_back();
        throw std::runtime_error("Failed to find a suitable Vulkan physical GPU! " + reasons);
    }

    m_physicalDevice = selectedGPU;
    m_queueFamilyIndices = findQueueFamilies(m_physicalDevice);

    auto properties = m_physicalDevice.getProperties();
    const SceneSetChoice choice = chooseSceneSet(properties);
    m_compactSceneSet = choice.set == SceneSet::Compact;
    if (m_compactSceneSet) {
        SUPERSONIC_LOG_INFO("VulkanDevice") << "The compact scene set (unlit draws only, no sky): " << choice.shortfall << "." << std::endl;
    } else if (!choice.shortfall.empty()) {
        SUPERSONIC_LOG_WARN("VulkanDevice") << properties.deviceName << " " << choice.shortfall
                                            << "; it is used anyway, with the full scene set." << std::endl;
    }
    SUPERSONIC_LOG_INFO("VulkanDevice") << "Selected Physical GPU: " << properties.deviceName
              << " (Type: " << (foundDiscreteGPU ? "Discrete GPU" : "Integrated/Other GPU") << ")"
              << std::endl;

    // What the renderer leans on, as THIS driver reports it: a log from a phone that dies later shows
    // whether a limit is tight (the scene's fragment stage uses seven storage buffers and one colour
    // output; the pipeline layouts, push constants and 4x multisampling are the others).
    const vk::PhysicalDeviceLimits& limits = properties.limits;
    SUPERSONIC_LOG_INFO("VulkanDevice") << "Limits: image 2D " << limits.maxImageDimension2D << ", framebuffer "
              << limits.maxFramebufferWidth << "x" << limits.maxFramebufferHeight << ", colour attachments "
              << limits.maxColorAttachments << ", descriptor sets " << limits.maxBoundDescriptorSets
              << ", per-stage uniform/storage/sampled/samplers "
              << limits.maxPerStageDescriptorUniformBuffers << "/" << limits.maxPerStageDescriptorStorageBuffers << "/"
              << limits.maxPerStageDescriptorSampledImages << "/" << limits.maxPerStageDescriptorSamplers
              << " (the scene stage uses " << kSceneFragmentSampledImages << " sampled images and " << kSceneFragmentSamplers
              << " samplers of the last two)"
              << ", per-stage resources " << limits.maxPerStageResources << ", fragment combined output "
              << limits.maxFragmentCombinedOutputResources << ", push constants " << limits.maxPushConstantsSize
              << ", uniform range " << limits.maxUniformBufferRange << ", storage range "
              << limits.maxStorageBufferRange << ", anisotropy " << limits.maxSamplerAnisotropy
              << ", framebuffer samples (colour 0x" << std::hex << static_cast<uint32_t>(limits.framebufferColorSampleCounts)
              << ", depth 0x" << static_cast<uint32_t>(limits.framebufferDepthSampleCounts) << ")" << std::dec
              << std::endl;
}

bool VulkanDevice::isDeviceSuitable(vk::PhysicalDevice device) {
    // The version in force is 1.2 unless the game said less would do
    // (GameManifest::minimumVulkanMinor): the engine uses nothing above 1.0
    // core, the stock Android 11 and 12 drivers of most phones report 1.1, and
    // older phones 1.0.
    const vk::PhysicalDeviceProperties properties = device.getProperties();
    if (properties.apiVersion < m_requiredApiVersion) {
        SUPERSONIC_LOG_INFO("VulkanDevice") << "Skipping " << properties.deviceName
                  << ": reports Vulkan "
                  << VK_API_VERSION_MAJOR(properties.apiVersion) << "."
                  << VK_API_VERSION_MINOR(properties.apiVersion)
                  << ", engine requires "
                  << VK_API_VERSION_MAJOR(m_requiredApiVersion) << "."
                  << VK_API_VERSION_MINOR(m_requiredApiVersion) << "." << std::endl;
        rejectDevice(properties.deviceName, "reports Vulkan " + std::to_string(VK_API_VERSION_MAJOR(properties.apiVersion)) +
                                                "." + std::to_string(VK_API_VERSION_MINOR(properties.apiVersion)) +
                                                ", the game needs " +
                                                std::to_string(VK_API_VERSION_MAJOR(m_requiredApiVersion)) + "." +
                                                std::to_string(VK_API_VERSION_MINOR(m_requiredApiVersion)) +
                                                " or newer");
        return false;
    }

    QueueFamilyIndices indices = findQueueFamilies(device);
    bool extensionsSupported = checkDeviceExtensionSupport(device);

    // Only a GPU with a queue that presents here may be asked about the surface: on a machine with several GPUs,
    // asking one that cannot is invalid use (VUID-...-surface-06211 and -06525). Such a GPU is rejected below.
    bool swapChainAdequate = false;
    if (extensionsSupported && indices.presentFamily.has_value()) {
        SwapChainSupportDetails swapChainSupport = querySwapChainSupport(device);
        swapChainAdequate = !swapChainSupport.formats.empty() && !swapChainSupport.presentModes.empty();
    }

    // The scene layout asks for more storage buffers than Vulkan guarantees
    // (renderer/SceneLimits.hpp): such a GPU gets the compact set where it may,
    // and one below Vulkan 1.1 that can take neither is turned away with the
    // reason rather than left to fail inside the driver.
    const SceneSetChoice choice = chooseSceneSet(properties);
    if (choice.set == SceneSet::Refused) {
        SUPERSONIC_LOG_INFO("VulkanDevice") << "Skipping " << properties.deviceName << ": " << choice.shortfall << "." << std::endl;
        rejectDevice(properties.deviceName, choice.shortfall);
        return false;
    }

    const bool suitable = indices.isComplete() && extensionsSupported && swapChainAdequate;
    if (!suitable) {
        rejectDevice(properties.deviceName,
                     !indices.isComplete() ? "has no graphics queue, or none that can present to the window"
                     : !extensionsSupported ? "does not offer VK_KHR_swapchain"
                                            : "offers no surface format or present mode for the window");
    }
    return suitable;
}

SceneSetChoice VulkanDevice::chooseSceneSet(const vk::PhysicalDeviceProperties& properties) const {
    return ChooseSceneSet(properties.limits.maxPerStageDescriptorStorageBuffers, properties.limits.maxFragmentCombinedOutputResources,
                          m_options.compactSceneAllowed, properties.apiVersion < VK_API_VERSION_1_1, m_options.compactSceneAsked);
}

void VulkanDevice::rejectDevice(const char* name, const std::string& reason) {
    m_rejections += std::string(name) + ": " + reason + ". ";
}

bool VulkanDevice::checkDeviceExtensionSupport(vk::PhysicalDevice device) {
    std::vector<vk::ExtensionProperties> availableExtensions = device.enumerateDeviceExtensionProperties();
    std::set<std::string> requiredExtensions(m_deviceExtensions.begin(), m_deviceExtensions.end());

    for (const auto& extension : availableExtensions) {
        requiredExtensions.erase(extension.extensionName);
    }

    return requiredExtensions.empty();
}

VulkanDevice::TimestampSupport VulkanDevice::GetTimestampSupport() const {
    TimestampSupport support;
    if (!m_queueFamilyIndices.graphicsFamily.has_value()) {
        support.reason = "the device has no graphics queue family";
        return support;
    }
    const std::vector<vk::QueueFamilyProperties> families = m_physicalDevice.getQueueFamilyProperties();
    const uint32_t family = m_queueFamilyIndices.graphicsFamily.value();
    if (family >= families.size()) {
        support.reason = "the graphics queue family is out of range";
        return support;
    }
    const vk::PhysicalDeviceLimits limits = m_physicalDevice.getProperties().limits;
    support.validBits = families[family].timestampValidBits;
    support.periodNs = limits.timestampPeriod;
    if (support.validBits == 0) {
        support.reason = "the graphics queue family has no valid timestamp bits";
    } else if (limits.timestampComputeAndGraphics == VK_FALSE) {
        support.reason = "the device does not give timestamps on every graphics and compute queue";
    } else if (!(support.periodNs > 0.0f)) {
        support.reason = "the device reports a timestamp period of zero";
    } else {
        support.supported = true;
    }
    return support;
}

QueueFamilyIndices VulkanDevice::findQueueFamilies(vk::PhysicalDevice device) const {
    QueueFamilyIndices indices;

    std::vector<vk::QueueFamilyProperties> queueFamilies = device.getQueueFamilyProperties();

    int i = 0;
    for (const auto& queueFamily : queueFamilies) {
        if (queueFamily.queueFlags & vk::QueueFlagBits::eGraphics) {
            indices.graphicsFamily = i;
        }

        vk::Bool32 presentSupport = device.getSurfaceSupportKHR(i, m_surface);
        if (presentSupport) {
            indices.presentFamily = i;
        }

        if (indices.isComplete()) {
            break;
        }

        i++;
    }

    return indices;
}

SwapChainSupportDetails VulkanDevice::querySwapChainSupport(vk::PhysicalDevice device) const {
    SwapChainSupportDetails details;
    details.capabilities = device.getSurfaceCapabilitiesKHR(m_surface);
    details.formats = device.getSurfaceFormatsKHR(m_surface);
    details.presentModes = device.getSurfacePresentModesKHR(m_surface);
    return details;
}

vk::Format VulkanDevice::FindSupportedFormat(
    const std::vector<vk::Format>& candidates,
    vk::ImageTiling tiling,
    vk::FormatFeatureFlags features) const {

    for (vk::Format format : candidates) {
        vk::FormatProperties props = m_physicalDevice.getFormatProperties(format);

        if (tiling == vk::ImageTiling::eLinear && (props.linearTilingFeatures & features) == features) {
            return format;
        } else if (tiling == vk::ImageTiling::eOptimal && (props.optimalTilingFeatures & features) == features) {
            return format;
        }
    }

    throw std::runtime_error("Failed to find supported format!");
}

vk::Format VulkanDevice::FindDepthFormat() const {
    return FindSupportedFormat(
        { vk::Format::eD32Sfloat, vk::Format::eD32SfloatS8Uint, vk::Format::eD24UnormS8Uint },
        vk::ImageTiling::eOptimal,
        vk::FormatFeatureFlagBits::eDepthStencilAttachment
    );
}

void VulkanDevice::createLogicalDevice() {
    QueueFamilyIndices indices = findQueueFamilies(m_physicalDevice);

    std::vector<vk::DeviceQueueCreateInfo> queueCreateInfos;
    std::set<uint32_t> uniqueQueueFamilies = {
        indices.graphicsFamily.value(),
        indices.presentFamily.value()
    };

    float queuePriority = 1.0f;
    for (uint32_t queueFamily : uniqueQueueFamilies) {
        vk::DeviceQueueCreateInfo queueCreateInfo{};
        queueCreateInfo.queueFamilyIndex = queueFamily;
        queueCreateInfo.queueCount = 1;
        queueCreateInfo.pQueuePriorities = &queuePriority;
        queueCreateInfos.push_back(queueCreateInfo);
    }

    // Nothing was ever enabled here. A zeroed PhysicalDeviceFeatures was passed
    // straight to createDevice, so every optional capability was off - which is
    // why every texture in the engine was sampled at mip 0 with no anisotropy.
    // The engine paid for 4x MSAA and then discarded the filtering that matters
    // more at a glancing angle: MSAA anti-aliases geometry edges, not texture
    // minification, so a textured floor shimmered and no amount of MSAA fixed it.
    //
    // Only what is used is requested. Enabling a feature the engine does not
    // exercise is not free - it can change driver behaviour and it fails device
    // creation outright where unsupported - so depthClamp, fillModeNonSolid,
    // multiDrawIndirect and textureCompressionBC stay off until something needs
    // them. m_features records what the device offered, so a caller can ask.
    m_features = m_physicalDevice.getFeatures();

    vk::PhysicalDeviceFeatures deviceFeatures{};
    deviceFeatures.samplerAnisotropy = m_features.samplerAnisotropy;

    // VK_EXT_memory_budget where the device offers it (HU13): the driver's own answer to what each heap may hold, which the allocator then reports in place
    // of its estimate. Not in the list a device must have. It needs vkGetPhysicalDeviceMemoryProperties2, which is core from 1.1.
    std::vector<const char*> extensions = m_deviceExtensions;
    if (GameRuntime::AllocatorVulkanMinor(VK_API_VERSION_MINOR(m_physicalDevice.getProperties().apiVersion),
                                          VK_API_VERSION_MINOR(m_instanceApiVersion)) >= 1) {
        for (const vk::ExtensionProperties& extension : m_physicalDevice.enumerateDeviceExtensionProperties()) {
            if (std::strcmp(extension.extensionName.data(), VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0) {
                extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
                m_memoryBudget = true;
                break;
            }
        }
    }

    vk::DeviceCreateInfo createInfo{};
    createInfo.queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size());
    createInfo.pQueueCreateInfos = queueCreateInfos.data();
    createInfo.pEnabledFeatures = &deviceFeatures;

#if defined(__APPLE__)
    // A device that advertises VK_KHR_portability_subset (MoltenVK does) must
    // have it enabled by whoever creates it: it is how the application says it
    // knows the device is not full Vulkan. MoltenVK works without it; the
    // validation layer reports it on every device creation. The name is spelled
    // out because its macro is in vulkan_beta.h.
    for (const vk::ExtensionProperties& extension : m_physicalDevice.enumerateDeviceExtensionProperties()) {
        if (std::strcmp(extension.extensionName.data(), "VK_KHR_portability_subset") == 0) {
            extensions.push_back("VK_KHR_portability_subset");
            break;
        }
    }
#endif
    createInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    createInfo.ppEnabledExtensionNames = extensions.data();

    m_device = m_physicalDevice.createDevice(createInfo);
    SUPERSONIC_LOG_INFO("VulkanDevice") << "Vulkan Logical Device created successfully." << std::endl;

    m_graphicsQueue = m_device.getQueue(indices.graphicsFamily.value(), 0);
    m_presentQueue = m_device.getQueue(indices.presentFamily.value(), 0);
}

void VulkanDevice::initVMA() {
    VmaAllocatorCreateInfo allocatorCreateInfo{};
    // The allocator calls the core functions of the version it is told, so it
    // is told no more than the selected device reports and the instance asked
    // for: 1.2 on a device that has it (as ever), 1.1 or 1.0 on an older one,
    // and 1.0 behind a 1.0 instance.
    const vk::PhysicalDeviceProperties reported = m_physicalDevice.getProperties();
    const uint32_t allocatorMinor = GameRuntime::AllocatorVulkanMinor(VK_API_VERSION_MINOR(reported.apiVersion),
                                                                      VK_API_VERSION_MINOR(m_instanceApiVersion));
    allocatorCreateInfo.vulkanApiVersion = VK_MAKE_API_VERSION(0, 1, allocatorMinor, 0);
    // The version the GPU really reports, which "Selected Physical GPU" does not say, and what the
    // allocator is told: the first thing a log from a phone with a 1.1 driver must show.
    SUPERSONIC_LOG_INFO("VulkanDevice") << "The GPU reports Vulkan " << VK_API_VERSION_MAJOR(reported.apiVersion) << "."
                                        << VK_API_VERSION_MINOR(reported.apiVersion) << "."
                                        << VK_API_VERSION_PATCH(reported.apiVersion) << " (driver "
                                        << reported.driverVersion << "); the allocator is told 1." << allocatorMinor
                                        << "." << std::endl;
    allocatorCreateInfo.instance = static_cast<VkInstance>(m_instance);
    allocatorCreateInfo.physicalDevice = static_cast<VkPhysicalDevice>(m_physicalDevice);
    allocatorCreateInfo.device = static_cast<VkDevice>(m_device);
    if (m_memoryBudget) allocatorCreateInfo.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;

#if defined(__ANDROID__)
    // VMA fetches its entry points at run time on Android (CMakeLists.txt says
    // why), starting from these two.
    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = &vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = &vkGetDeviceProcAddr;
    allocatorCreateInfo.pVulkanFunctions = &functions;
#endif

    VkResult result = vmaCreateAllocator(&allocatorCreateInfo, &m_allocator);
    if (result != VK_SUCCESS) {
        throw std::runtime_error("Failed to initialize Vulkan Memory Allocator (VMA)! VkResult: " + std::to_string(static_cast<int>(result)));
    }

    SUPERSONIC_LOG_INFO("VulkanDevice") << "VmaAllocator initialized successfully." << std::endl;
}


vk::SampleCountFlagBits VulkanDevice::GetMaxUsableSampleCount(vk::SampleCountFlagBits cap) const {
    if (!m_physicalDevice) return vk::SampleCountFlagBits::e1;

    const vk::PhysicalDeviceProperties properties = m_physicalDevice.getProperties();
    const vk::SampleCountFlags counts = properties.limits.framebufferColorSampleCounts &
                                        properties.limits.framebufferDepthSampleCounts;

    // Descending, so the first hit is the best the device and the cap agree on.
    const vk::SampleCountFlagBits ladder[] = {
        vk::SampleCountFlagBits::e64, vk::SampleCountFlagBits::e32,
        vk::SampleCountFlagBits::e16, vk::SampleCountFlagBits::e8,
        vk::SampleCountFlagBits::e4,  vk::SampleCountFlagBits::e2,
    };
    for (const vk::SampleCountFlagBits bit : ladder) {
        if (static_cast<uint32_t>(bit) > static_cast<uint32_t>(cap)) continue;
        if (counts & bit) return bit;
    }
    return vk::SampleCountFlagBits::e1;
}


void VulkanDevice::DeferDestroy(std::function<void()> deleter) {
    if (!deleter) return;
    m_pendingDestroys.push_back({ m_frameNumber, std::move(deleter) });
}

void VulkanDevice::CollectGarbage(uint64_t completedFrame) {
    // Stable partition rather than erase-in-loop: a deleter can, in principle,
    // queue another destroy, and iterating a vector being appended to is how
    // that turns into a dangling iterator.
    std::vector<PendingDestroy> keep;
    keep.reserve(m_pendingDestroys.size());

    std::vector<PendingDestroy> run;
    for (auto& pending : m_pendingDestroys) {
        if (pending.frame <= completedFrame) {
            run.push_back(std::move(pending));
        } else {
            keep.push_back(std::move(pending));
        }
    }
    m_pendingDestroys = std::move(keep);

    for (auto& pending : run) {
        pending.deleter();
    }
}

void VulkanDevice::FlushDeferredDestroys() {
    std::vector<PendingDestroy> all = std::move(m_pendingDestroys);
    m_pendingDestroys.clear();
    for (auto& pending : all) {
        pending.deleter();
    }
}

MemoryFigures VulkanDevice::MemoryHeaps() const {
    MemoryFigures figures;
    figures.driverBudget = m_memoryBudget;
    if (!m_allocator) return figures;
    // The allocator keeps the driver's answer until the frame index moves; asked for now, it is read again.
    vmaSetCurrentFrameIndex(m_allocator, static_cast<uint32_t>(m_frameNumber));

    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(m_allocator, &properties);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(m_allocator, budgets.data());
    for (uint32_t i = 0; i < properties->memoryHeapCount; ++i) {
        MemoryHeapFigure heap;
        heap.index = i;
        heap.deviceLocal = (properties->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
        heap.sizeBytes = properties->memoryHeaps[i].size;
        heap.budgetBytes = budgets[i].budget;
        heap.usageBytes = budgets[i].usage;
        heap.blockBytes = budgets[i].statistics.blockBytes;
        heap.allocatedBytes = budgets[i].statistics.allocationBytes;
        figures.heaps.push_back(heap);
    }
    return figures;
}

} // namespace Supersonic

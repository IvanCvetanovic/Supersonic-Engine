#pragma once

#include <vector>
#include <iostream>
#include <string>

#include <vulkan/vulkan.hpp>

// VMA placeholder include (VMA implementation is in VulkanContext.cpp)
#include <vk_mem_alloc.h>

// Whether to request VK_LAYER_KHRONOS_validation. CMake defines this; the
// fallback reproduces the old behaviour exactly for a build that does not.
//
// It is decoupled from NDEBUG on purpose. Validation used to be available only
// in Debug builds, and the Linux CI job builds Release deliberately - the
// runner's memory does not survive Debug's -O0 -g across forty translation
// units. Tying the layers to the build type therefore meant the one job that
// could have run them structurally could not.
#ifndef SUPERSONIC_ENABLE_VALIDATION
#  ifdef NDEBUG
#    define SUPERSONIC_ENABLE_VALIDATION 0
#  else
#    define SUPERSONIC_ENABLE_VALIDATION 1
#  endif
#endif

namespace Supersonic {

class VulkanContext {
public:
    // `assumeOneZero` asks for a Vulkan 1.0 instance whatever the system offers
    // (LaunchOptions::vulkanOneZero).
    //
    // `requestDebugUtils` asks for VK_EXT_debug_utils even without the validation layers (the capture labels:
    // LaunchOptions::debugLabels, GameManifest::debugLabels), and only if the loader offers it; it is off by default because the
    // extension reaches the instance of a shipped phone build, where an older loader may mishandle what it adds.
    explicit VulkanContext(const std::vector<const char*>& windowExtensions, bool assumeOneZero = false,
                           bool requestDebugUtils = false);
    ~VulkanContext();

    VulkanContext(const VulkanContext&) = delete;
    VulkanContext& operator=(const VulkanContext&) = delete;

    vk::Instance GetInstance() const { return m_instance; }

    // The version the instance was asked for (VkApplicationInfo::apiVersion):
    // 1.2, or 1.0 on a system whose loader speaks nothing newer.
    uint32_t GetApiVersion() const { return m_apiVersion; }

    // How many ERROR-severity validation messages have been reported, process
    // wide. The messenger callback is invoked by the driver on whichever thread
    // made the offending call, so this is an atomic and not a plain counter.
    //
    // The point is the exit status. debugCallback printed to cerr and returned
    // VK_FALSE, so a run that emitted a hundred validation errors still exited
    // 0 and any CI step wrapping it passed. A message nobody's build fails on
    // is a message nobody reads.
    static unsigned ValidationErrorCount();
    static bool ValidationLayersActive();

    // Whether the instance was created with VK_EXT_debug_utils: the validation layers want it, or it was asked for and offered.
    // DebugLabels::Load wants this, and nothing else decides whether the label functions may be looked up.
    bool HasDebugUtils() const { return m_debugUtilsEnabled; }

    // Note: there is deliberately no GetAllocator() here. The VMA allocator
    // needs a physical and logical device, so it belongs to - and is owned by -
    // VulkanDevice. This class previously exposed a member that nothing ever
    // assigned, so every caller would have received VK_NULL_HANDLE.

private:
    void createInstance(const std::vector<const char*>& windowExtensions, bool assumeOneZero, bool requestDebugUtils);
    void setupDebugMessenger();
    bool checkValidationLayerSupport();
    std::vector<const char*> getRequiredExtensions(const std::vector<const char*>& windowExtensions, bool requestDebugUtils);

    vk::Instance m_instance{nullptr};
    uint32_t m_apiVersion{VK_API_VERSION_1_2};
    VkDebugUtilsMessengerEXT m_debugMessenger{VK_NULL_HANDLE};
    bool m_debugUtilsEnabled{false};

    const std::vector<const char*> m_validationLayers = {
        "VK_LAYER_KHRONOS_validation"
    };

    const bool m_enableValidationLayers = SUPERSONIC_ENABLE_VALIDATION != 0;
};

} // namespace Supersonic

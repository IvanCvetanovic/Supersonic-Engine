// VMA_IMPLEMENTATION lives in VmaImplementation.cpp so its warnings can be
// suppressed without suppressing warnings here.
#include "renderer/VulkanContext.hpp"
#include "core/GameRuntime.hpp"
#include "core/Log.hpp"

#include <string>
#include <stdexcept>
#include <iostream>
#include <cstring>
#include <atomic>

namespace Supersonic {

namespace {
// The driver calls the messenger on whichever thread made the offending call,
// so these are atomics rather than plain counters.
std::atomic<unsigned> g_validationErrors{0};
std::atomic<bool> g_validationActive{false};
} // namespace

unsigned VulkanContext::ValidationErrorCount() {
    return g_validationErrors.load(std::memory_order_relaxed);
}

bool VulkanContext::ValidationLayersActive() {
    return g_validationActive.load(std::memory_order_relaxed);
}

static VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
    VkDebugUtilsMessageTypeFlagsEXT messageType,
    const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
    void* pUserData) {

    (void)pUserData;

    // Severity was discarded here, which is why an error and a warning were
    // equally invisible to anything but a human reading the console.
    const bool isError = (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0;

    // ONLY VALIDATION ERRORS ARE COUNTED, and the type is what says so.
    //
    // The LOADER reports through this callback too, at error severity, about
    // things that are not this engine's Vulkan usage at all - a layer manifest
    // registered on the machine whose file is missing, for instance. A box with
    // Steam installed emits two of those before the first frame is drawn:
    //
    //   loader_get_json: Failed to open JSON file ...SteamOverlayVulkanLayer64.json
    //   loader_get_json: Failed to open JSON file ...SteamFossilizeVulkanLayer64.json
    //
    // They were counted, and Magic Portals' main fails the run on a non-zero
    // count - so every validation-enabled run on that machine exited non-zero
    // however clean the rendering was. A gate that fails for somebody else's
    // broken manifest is a gate people learn to ignore, which costs more than
    // having no gate at all.
    //
    // Still LOGGED, whatever the type: a missing layer manifest is worth
    // seeing. It simply is not a verdict on this engine.
    const bool isValidation = (messageType & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT) != 0;
    if (isError && isValidation) g_validationErrors.fetch_add(1, std::memory_order_relaxed);

    // Through the log, so the editor console shows validation output next
    // to everything else rather than only in a terminal nobody has open.
    // With the message's id name (VUID-..., SYNC-HAZARD-...): validation layer 1.4.341 no longer puts a hazard's in
    // the text (a VUID is still there, in its link to the specification), and `tools/check.sh validation` looks for
    // SYNC-HAZARD to prove that hazards are being looked for.
    const std::string name = pCallbackData->pMessageIdName ? std::string(pCallbackData->pMessageIdName) + ": " : "";
    if (isError) {
        SUPERSONIC_LOG_ERROR("Validation") << name << pCallbackData->pMessage;
    } else {
        SUPERSONIC_LOG_WARN("Validation") << name << pCallbackData->pMessage;
    }

    // Still VK_FALSE: aborting the offending call would change engine behaviour
    // under validation, and the whole value of the layer is that it observes
    // without altering. The exit status carries the verdict instead.
    return VK_FALSE;
}

static VkResult CreateDebugUtilsMessengerEXT(
    VkInstance instance,
    const VkDebugUtilsMessengerCreateInfoEXT* pCreateInfo,
    const VkAllocationCallbacks* pAllocator,
    VkDebugUtilsMessengerEXT* pDebugMessenger) {
    
    auto func = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
    if (func != nullptr) {
        return func(instance, pCreateInfo, pAllocator, pDebugMessenger);
    } else {
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
}

static void DestroyDebugUtilsMessengerEXT(
    VkInstance instance,
    VkDebugUtilsMessengerEXT debugMessenger,
    const VkAllocationCallbacks* pAllocator) {
    
    auto func = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
    if (func != nullptr) {
        func(instance, debugMessenger, pAllocator);
    }
}

VulkanContext::VulkanContext(const std::vector<const char*>& windowExtensions, bool assumeOneZero, bool requestDebugUtils) {
    createInstance(windowExtensions, assumeOneZero, requestDebugUtils);
    setupDebugMessenger();
}

VulkanContext::~VulkanContext() {
    if (m_enableValidationLayers && m_debugMessenger != VK_NULL_HANDLE) {
        DestroyDebugUtilsMessengerEXT(m_instance, m_debugMessenger, nullptr);
        m_debugMessenger = VK_NULL_HANDLE;
    }

    if (m_instance) {
        m_instance.destroy();
        m_instance = nullptr;
    }
}

bool VulkanContext::checkValidationLayerSupport() {
    uint32_t layerCount = 0;
    vkEnumerateInstanceLayerProperties(&layerCount, nullptr);

    std::vector<VkLayerProperties> availableLayers(layerCount);
    vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data());

    for (const char* layerName : m_validationLayers) {
        bool layerFound = false;
        for (const auto& layerProperties : availableLayers) {
            if (std::strcmp(layerName, layerProperties.layerName) == 0) {
                layerFound = true;
                break;
            }
        }
        if (!layerFound) {
            return false;
        }
    }
    return true;
}

// The instance extensions the loader offers. Shared by the one ask that is conditional on it everywhere (the capture labels) and
// by the Apple portability pair.
static const std::vector<VkExtensionProperties>& instanceExtensionsOffered() {
    static const std::vector<VkExtensionProperties> available = [] {
        uint32_t availableCount = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &availableCount, nullptr);
        std::vector<VkExtensionProperties> found(availableCount);
        vkEnumerateInstanceExtensionProperties(nullptr, &availableCount, found.data());
        found.resize(availableCount);
        return found;
    }();
    return available;
}

static bool instanceExtensionOffered(const char* name) {
    for (const VkExtensionProperties& extension : instanceExtensionsOffered()) {
        if (std::strcmp(extension.extensionName, name) == 0) return true;
    }
    return false;
}

std::vector<const char*> VulkanContext::getRequiredExtensions(const std::vector<const char*>& windowExtensions,
                                                              bool requestDebugUtils) {
    std::vector<const char*> extensions = windowExtensions;

    if (m_enableValidationLayers) {
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        m_debugUtilsEnabled = true;
    } else if (requestDebugUtils) {
        // Asked for, and only if the loader offers it: an extension the instance does not have fails vkCreateInstance outright,
        // and the label request is a convenience that must never be the reason a start fails.
        if (instanceExtensionOffered(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            m_debugUtilsEnabled = true;
        } else {
            SUPERSONIC_LOG_INFO("VulkanContext") << "Capture labels were asked for and the loader does not offer "
                                                 << VK_EXT_DEBUG_UTILS_EXTENSION_NAME << "; the frame is drawn without them."
                                                 << std::endl;
        }
    }

#if defined(__APPLE__)
    // MoltenVK is a portability driver. Since loader 1.3.216 it is not
    // enumerated at all unless this extension is requested and the portability
    // bit is set on the create info, so vkCreateInstance returned
    // VK_ERROR_INCOMPATIBLE_DRIVER on every Mac.
    //
    // Asked for only where offered. A loader always offers both; MoltenVK
    // linked directly (iOS, and a macOS build that names
    // SUPERSONIC_MOLTENVK_LIBRARY) answers for itself, and an extension the
    // instance does not have fails vkCreateInstance outright.
    if (instanceExtensionOffered(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    }
    if (instanceExtensionOffered(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
    }
#endif

    return extensions;
}

void VulkanContext::createInstance(const std::vector<const char*>& windowExtensions, bool assumeOneZero, bool requestDebugUtils) {
    if (m_enableValidationLayers && !checkValidationLayerSupport()) {
        // This used to be a bare one-line warning that scrolled past in the
        // startup log while ARCHITECTURE.md claimed validation was enabled on
        // all Debug builds. Two showstopper bugs survived six commits behind it,
        // so the consequence is now spelled out.
        SUPERSONIC_LOG_WARN("VulkanContext") <<
            "\n"
            "================================================================\n"
            "  WARNING: VK_LAYER_KHRONOS_validation is NOT available.\n"
            "\n"
            "  This is a Debug build, so the engine expects it. Without it,\n"
            "  invalid Vulkan usage is not diagnosed - it becomes a driver\n"
            "  crash or silent corruption instead of a clear error message.\n"
            "\n"
            "  Install the Vulkan SDK, or point VK_LAYER_PATH at a directory\n"
            "  containing VkLayer_khronos_validation.json.\n"
            "\n"
            "  Continuing WITHOUT validation.\n"
            "================================================================";
    }

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Supersonic Engine";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "Supersonic";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    // What the system's loader speaks. A 1.0 loader has no vkEnumerateInstanceVersion,
    // so it is looked up and never linked against (Android 8's libvulkan does not
    // export it), and it refuses an instance that asks for anything above 1.0
    // (VK_ERROR_INCOMPATIBLE_DRIVER); GameRuntime::InstanceVulkanMinor picks.
    uint32_t loaderVersion = VK_API_VERSION_1_0;
    const auto enumerateVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    if (enumerateVersion != nullptr && enumerateVersion(&loaderVersion) != VK_SUCCESS) {
        loaderVersion = VK_API_VERSION_1_0;
    }
    if (assumeOneZero) loaderVersion = VK_API_VERSION_1_0;
    m_apiVersion = VK_MAKE_API_VERSION(
        0, 1, GameRuntime::InstanceVulkanMinor(VK_API_VERSION_MAJOR(loaderVersion), VK_API_VERSION_MINOR(loaderVersion)), 0);
    appInfo.apiVersion = m_apiVersion;
    SUPERSONIC_LOG_INFO("VulkanContext") << "The system's Vulkan loader speaks " << VK_API_VERSION_MAJOR(loaderVersion) << "."
                                         << VK_API_VERSION_MINOR(loaderVersion) << (assumeOneZero ? " (as asked by --vulkan-1-0)" : "")
                                         << "; the instance asks for " << VK_API_VERSION_MAJOR(m_apiVersion) << "."
                                         << VK_API_VERSION_MINOR(m_apiVersion) << "." << std::endl;

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;

    auto requiredExtensions = getRequiredExtensions(windowExtensions, requestDebugUtils);
#if defined(__APPLE__)
    // The bit goes with the extension (getRequiredExtensions asks for it only
    // where offered): set without it, the create info is invalid.
    for (const char* name : requiredExtensions) {
        if (std::strcmp(name, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) == 0) {
            createInfo.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
        }
    }
#endif
    createInfo.enabledExtensionCount = static_cast<uint32_t>(requiredExtensions.size());
    createInfo.ppEnabledExtensionNames = requiredExtensions.data();

    VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
    if (m_enableValidationLayers && checkValidationLayerSupport()) {
        createInfo.enabledLayerCount = static_cast<uint32_t>(m_validationLayers.size());
        createInfo.ppEnabledLayerNames = m_validationLayers.data();

        debugCreateInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debugCreateInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                           VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debugCreateInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                      VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debugCreateInfo.pfnUserCallback = debugCallback;
        createInfo.pNext = reinterpret_cast<VkDebugUtilsMessengerCreateInfoEXT*>(&debugCreateInfo);
    } else {
        createInfo.enabledLayerCount = 0;
        createInfo.pNext = nullptr;
    }

    VkInstance rawInstance = VK_NULL_HANDLE;
    VkResult result = vkCreateInstance(&createInfo, nullptr, &rawInstance);
    if (result != VK_SUCCESS) {
        throw std::runtime_error("Failed to create Vulkan Instance! VkResult: " + std::to_string(static_cast<int>(result)) +
                                 " (" + vk::to_string(static_cast<vk::Result>(result)) + ")");
    }

    m_instance = rawInstance;
    SUPERSONIC_LOG_INFO("VulkanContext") << "Vulkan Instance created successfully." << std::endl;
}

void VulkanContext::setupDebugMessenger() {
    if (!m_enableValidationLayers) return;

    // THE LAYER, not the messenger. These are two different things and the
    // difference is the whole value of the flag below.
    //
    // VK_EXT_debug_utils is an EXTENSION, provided by the loader and the
    // driver, and creating a messenger through it succeeds perfectly well with
    // no validation layer present at all - it simply has nothing to report.
    // createInstance already declines to enable the layer when it is missing
    // (see the warning above it), so without this guard the two disagree:
    // the instance runs unvalidated while ValidationLayersActive() answers
    // true.
    //
    // That is not hypothetical. A Release build of Magic Portals was configured
    // with validation ON, printed "Vulkan validation layers: ACTIVE" at
    // startup, and wrote the "Continuing WITHOUT validation" banner to stderr
    // in the same run - and the silent log was very nearly read as evidence
    // that its frames were clean. The comment in the header warns about exactly
    // this misreading; the flag itself was what made it possible.
    if (!checkValidationLayerSupport()) return;

    VkDebugUtilsMessengerCreateInfoEXT createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    createInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                  VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                  VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    createInfo.pfnUserCallback = debugCallback;

    VkResult res = CreateDebugUtilsMessengerEXT(m_instance, &createInfo, nullptr, &m_debugMessenger);
    if (res != VK_SUCCESS) {
        SUPERSONIC_LOG_WARN("VulkanContext") << "Could not create Vulkan Debug Messenger callback (VkResult: " << res << ")" << std::endl;
    } else {
        g_validationActive.store(true, std::memory_order_relaxed);
        SUPERSONIC_LOG_INFO("VulkanContext") << "Vulkan Debug Messenger initialized successfully." << std::endl;
    }
}

} // namespace Supersonic

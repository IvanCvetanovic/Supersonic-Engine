#include "renderer/VulkanSwapchain.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace Supersonic {

VulkanSwapchain::VulkanSwapchain(VulkanDevice& device, Window& window, bool readable, PresentPreference preference)
    : m_deviceRef(device), m_device(device.GetDevice()), m_present(preference), m_wantReadable(readable) {
    if (!m_device) {
        throw std::runtime_error("Cannot create VulkanSwapchain with null logical device!");
    }

    createSwapChain(window);
    createImageViews();
}

VulkanSwapchain::~VulkanSwapchain() {
    Cleanup();
}

void VulkanSwapchain::Cleanup() {
    for (auto imageView : m_swapChainImageViews) {
        if (imageView) {
            m_device.destroyImageView(imageView);
        }
    }
    m_swapChainImageViews.clear();

    if (m_swapChain) {
        m_device.destroySwapchainKHR(m_swapChain);
        m_swapChain = nullptr;
    }
}

void VulkanSwapchain::Recreate(Window& window) {
    Cleanup();
    createSwapChain(window);
    createImageViews();
}

vk::SurfaceFormatKHR VulkanSwapchain::chooseSwapSurfaceFormat(const std::vector<vk::SurfaceFormatKHR>& availableFormats) {
    // UNORM, not SRGB.
    //
    // Everything drawn into this surface is already sRGB-encoded: the scene
    // shader encodes its own output, and ImGui's style colours are authored as
    // display-referred sRGB and written through a backend that performs no
    // colour conversion. An SRGB surface would encode all of it a second time,
    // which is why the theme's near-black (0.10, 0.10, 0.12) panels rendered as
    // mid-grey and the whole dark ramp collapsed into one narrow band.
    for (const auto& availableFormat : availableFormats) {
        if ((availableFormat.format == vk::Format::eB8G8R8A8Unorm ||
             availableFormat.format == vk::Format::eR8G8B8A8Unorm) &&
            availableFormat.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) {
            return availableFormat;
        }
    }
    return availableFormats[0];
}

namespace {

// The one place that knows how Vulkan spells the engine's four modes (core/PresentChoice.hpp). A mode the engine has no use for
// (the shared-refresh modes of an extension) maps to nothing and is not offered.
bool ToEngineMode(vk::PresentModeKHR mode, PresentMode& out) {
    switch (mode) {
        case vk::PresentModeKHR::eImmediate:   out = PresentMode::Immediate; return true;
        case vk::PresentModeKHR::eMailbox:     out = PresentMode::Mailbox; return true;
        case vk::PresentModeKHR::eFifo:        out = PresentMode::Fifo; return true;
        case vk::PresentModeKHR::eFifoRelaxed: out = PresentMode::FifoRelaxed; return true;
        default: return false;
    }
}

vk::PresentModeKHR ToVulkanMode(PresentMode mode) {
    switch (mode) {
        case PresentMode::Immediate:   return vk::PresentModeKHR::eImmediate;
        case PresentMode::Mailbox:     return vk::PresentModeKHR::eMailbox;
        case PresentMode::FifoRelaxed: return vk::PresentModeKHR::eFifoRelaxed;
        case PresentMode::Fifo:        break;
    }
    return vk::PresentModeKHR::eFifo;
}

} // namespace

vk::PresentModeKHR VulkanSwapchain::chooseSwapPresentMode(const std::vector<vk::PresentModeKHR>& availablePresentModes) {
    // The surface's list, in the engine's own words, remembered so a settings menu can grey a row out and logged whole beside the
    // choice: until now only the choice was logged, which is no help when the question is why a mode a game asked for was not
    // the one it got.
    std::vector<PresentMode> offered;
    m_presentModesOffered.clear();
    std::string listed;
    int others = 0;
    for (const vk::PresentModeKHR available : availablePresentModes) {
        PresentMode mode;
        if (!ToEngineMode(available, mode)) {
            ++others;
            continue;
        }
        offered.push_back(mode);
        m_presentModesOffered.emplace_back(Supersonic::PresentModeName(mode));
        listed += (listed.empty() ? "" : ", ") + std::string(Supersonic::PresentModeName(mode));
    }
    if (others > 0) listed += " (and " + std::to_string(others) + " the engine does not use)";

    const PresentPreference preference = m_present.Wanted();
    const PresentChoice choice = ChoosePresentMode(preference, offered);
    SUPERSONIC_LOG_INFO("VulkanSwapchain")
        << "Present modes offered: " << (listed.empty() ? "none listed" : listed) << ". Asked " << PresentPreferenceName(preference)
        << ", using " << Supersonic::PresentModeName(choice.mode)
        << (choice.asked ? "" : " (the surface does not offer what was asked for, so this is the fallback)") << "." << std::endl;

    // The line that has always been here, for Auto, word for word: both live games' notes tell a person to read it out of a
    // player's log ("its log's `Present Mode:` line says"), so it is still written, after the new one. Any other preference names
    // what it asked for.
    if (preference == PresentPreference::Auto && choice.mode == PresentMode::Mailbox) {
        SUPERSONIC_LOG_INFO("VulkanSwapchain") << "Present Mode: Mailbox (Triple Buffering)" << std::endl;
    } else if (preference == PresentPreference::Auto) {
        SUPERSONIC_LOG_INFO("VulkanSwapchain") << "Present Mode: FIFO (V-Sync Fallback)" << std::endl;
    } else {
        SUPERSONIC_LOG_INFO("VulkanSwapchain") << "Present Mode: " << Supersonic::PresentModeName(choice.mode) << " (asked "
                                               << PresentPreferenceName(preference) << ")" << std::endl;
    }
    return ToVulkanMode(choice.mode);
}

vk::Extent2D VulkanSwapchain::chooseSwapExtent(const vk::SurfaceCapabilitiesKHR& capabilities, Window& window) {
#if !SUPERSONIC_WINDOW_GLFW
    // As reported, NOT swapped for the rotation. A landscape app on a portrait
    // panel is told 1280x720 with a quarter-turn currentTransform (measured on
    // the Android emulator): the extent is the WINDOW's, in the app's
    // orientation, and the transform says how the display is turned under it.
    // Swapping is for a swapchain that pre-rotates (preTransform =
    // currentTransform, rendering sideways into panel-shaped images); this one
    // presents with IDENTITY and lets the compositor turn it (createSwapChain),
    // so its images are the window's shape. Swapped, the whole frame came out
    // 720x1280 and was squeezed into the landscape window.
    if (capabilities.currentExtent.width == std::numeric_limits<uint32_t>::max()) {
        int width = 0;
        int height = 0;
        window.GetFramebufferSize(width, height);
        return vk::Extent2D{static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
    }
    return capabilities.currentExtent;
#else
    if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max()) {
        return capabilities.currentExtent;
    } else {
        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(window.GetNativeWindow(), &width, &height);

        vk::Extent2D actualExtent = {
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(height)
        };

        actualExtent.width = std::clamp(actualExtent.width,
                                        capabilities.minImageExtent.width,
                                        capabilities.maxImageExtent.width);
        actualExtent.height = std::clamp(actualExtent.height,
                                         capabilities.minImageExtent.height,
                                         capabilities.maxImageExtent.height);

        return actualExtent;
    }
#endif
}

void VulkanSwapchain::createSwapChain(Window& window) {
    SwapChainSupportDetails swapChainSupport = m_deviceRef.QuerySwapChainSupport();

    vk::SurfaceFormatKHR surfaceFormat = chooseSwapSurfaceFormat(swapChainSupport.formats);
    vk::PresentModeKHR presentMode = chooseSwapPresentMode(swapChainSupport.presentModes);
    m_presentModeName = vk::to_string(presentMode);
    vk::Extent2D extent = chooseSwapExtent(swapChainSupport.capabilities, window);

    uint32_t imageCount = swapChainSupport.capabilities.minImageCount + 1;
    if (swapChainSupport.capabilities.maxImageCount > 0 &&
        imageCount > swapChainSupport.capabilities.maxImageCount) {
        imageCount = swapChainSupport.capabilities.maxImageCount;
    }

    vk::SwapchainCreateInfoKHR createInfo{};
    createInfo.surface = m_deviceRef.GetSurface();
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = surfaceFormat.format;
    createInfo.imageColorSpace = surfaceFormat.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = vk::ImageUsageFlagBits::eColorAttachment;

    // Copyable only when asked for and offered. A usage the surface does not
    // list is invalid, not merely ignored, and colour attachment is the only
    // one Vulkan guarantees - so an unoffered readback fails the capture, never
    // the swapchain.
    m_readable = m_wantReadable && static_cast<bool>(swapChainSupport.capabilities.supportedUsageFlags &
                                                     vk::ImageUsageFlagBits::eTransferSrc);
    if (m_readable) {
        createInfo.imageUsage |= vk::ImageUsageFlagBits::eTransferSrc;
    } else if (m_wantReadable) {
        SUPERSONIC_LOG_ERROR("VulkanSwapchain")
            << "A readable swapchain was asked for, but this surface does not offer transfer-source "
               "images; the frame cannot be read back." << std::endl;
    }

    QueueFamilyIndices indices = m_deviceRef.GetQueueFamilyIndices();
    uint32_t queueFamilyIndices[] = {
        indices.graphicsFamily.value(),
        indices.presentFamily.value()
    };

    if (indices.graphicsFamily != indices.presentFamily) {
        createInfo.imageSharingMode = vk::SharingMode::eConcurrent;
        createInfo.queueFamilyIndexCount = 2;
        createInfo.pQueueFamilyIndices = queueFamilyIndices;
    } else {
        createInfo.imageSharingMode = vk::SharingMode::eExclusive;
        createInfo.queueFamilyIndexCount = 0;
        createInfo.pQueueFamilyIndices = nullptr;
    }

    createInfo.preTransform = swapChainSupport.capabilities.currentTransform;
    createInfo.compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque;
#if !SUPERSONIC_WINDOW_GLFW
    {
        const vk::SurfaceCapabilitiesKHR& caps = swapChainSupport.capabilities;
        // IDENTITY, so the images are in the app's orientation and nothing
        // drawn into them has to know which way the display is turned; the
        // compositor rotates them. The alternative - matching currentTransform
        // and rotating every pass into panel-shaped images - saves the
        // compositor that work and is a renderer change, not a platform one.
        // chooseSwapExtent agrees.
        if (caps.supportedTransforms & vk::SurfaceTransformFlagBitsKHR::eIdentity) {
            createInfo.preTransform = vk::SurfaceTransformFlagBitsKHR::eIdentity;
        }
        // Android offers INHERIT and not always OPAQUE; asking for one the
        // surface does not list is invalid, not merely ignored.
        if (!(caps.supportedCompositeAlpha & vk::CompositeAlphaFlagBitsKHR::eOpaque)) {
            createInfo.compositeAlpha = (caps.supportedCompositeAlpha & vk::CompositeAlphaFlagBitsKHR::eInherit)
                                            ? vk::CompositeAlphaFlagBitsKHR::eInherit
                                            : vk::CompositeAlphaFlagBitsKHR::ePreMultiplied;
        }
        SUPERSONIC_LOG_INFO("VulkanSwapchain")
            << "Surface transform " << vk::to_string(caps.currentTransform) << ", presenting with "
            << vk::to_string(createInfo.preTransform) << "; format " << vk::to_string(surfaceFormat.format)
            << ", " << vk::to_string(presentMode) << ".";
    }
#endif
    createInfo.presentMode = presentMode;
    // Clipped lets the driver skip pixels no one can see - under another
    // window, or all of them when the window is hidden - and leaves them
    // undefined to a reader. A swapchain that is read back owns every pixel.
    createInfo.clipped = m_readable ? VK_FALSE : VK_TRUE;
    createInfo.oldSwapchain = nullptr;

    m_swapChain = m_device.createSwapchainKHR(createInfo);
    // From here this build exists: what it was built with is what is in force, whether or not a later step of it throws.
    m_present.Built();
    ++m_buildCount;
    m_swapChainImageFormat = surfaceFormat.format;
    m_swapChainExtent = extent;

    m_swapChainImages = m_device.getSwapchainImagesKHR(m_swapChain);

    SUPERSONIC_LOG_INFO("VulkanSwapchain") << "Swapchain created successfully with "
              << m_swapChainImages.size() << " images ("
              << m_swapChainExtent.width << "x" << m_swapChainExtent.height << ", "
              << vk::to_string(m_swapChainImageFormat) << (m_readable ? ", readable" : "") << ")."
              << std::endl;
}

void VulkanSwapchain::createImageViews() {
    m_swapChainImageViews.resize(m_swapChainImages.size());

    for (size_t i = 0; i < m_swapChainImages.size(); i++) {
        vk::ImageViewCreateInfo createInfo{};
        createInfo.image = m_swapChainImages[i];
        createInfo.viewType = vk::ImageViewType::e2D;
        createInfo.format = m_swapChainImageFormat;
        createInfo.components.r = vk::ComponentSwizzle::eIdentity;
        createInfo.components.g = vk::ComponentSwizzle::eIdentity;
        createInfo.components.b = vk::ComponentSwizzle::eIdentity;
        createInfo.components.a = vk::ComponentSwizzle::eIdentity;
        createInfo.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
        createInfo.subresourceRange.baseMipLevel = 0;
        createInfo.subresourceRange.levelCount = 1;
        createInfo.subresourceRange.baseArrayLayer = 0;
        createInfo.subresourceRange.layerCount = 1;

        m_swapChainImageViews[i] = m_device.createImageView(createInfo);
    }

    SUPERSONIC_LOG_INFO("VulkanSwapchain") << "Created " << m_swapChainImageViews.size()
              << " Swapchain Image Views." << std::endl;
}

} // namespace Supersonic

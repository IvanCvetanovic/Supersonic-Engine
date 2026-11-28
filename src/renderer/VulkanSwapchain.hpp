#pragma once

#include <string>
#include <vector>

#include <vulkan/vulkan.hpp>

#include "core/PresentChoice.hpp"
#include "renderer/VulkanDevice.hpp"
#include "platform/Window.hpp"

namespace Supersonic {

class VulkanSwapchain {
public:
    // `readable` asks for images that can be copied from, so the finished
    // frame - UI included - can be read back (--screenshot-ui). Granted only
    // where the surface lists eTransferSrc among its supported usages;
    // IsReadable() says whether it was. Off, the swapchain is exactly what it
    // always was.
    //
    // `preference` is the present mode the swapchain is built with (core/PresentChoice.hpp); Auto, the default, is the rule it
    // has always had (Mailbox if the surface lists it, else FIFO), so a caller that names none builds what it always built.
    VulkanSwapchain(VulkanDevice& device, Window& window, bool readable = false,
                    PresentPreference preference = PresentPreference::Auto);
    ~VulkanSwapchain();

    VulkanSwapchain(const VulkanSwapchain&) = delete;
    VulkanSwapchain& operator=(const VulkanSwapchain&) = delete;

    vk::SwapchainKHR GetSwapChain() const { return m_swapChain; }
    vk::Format GetImageFormat() const { return m_swapChainImageFormat; }
    vk::Extent2D GetExtent() const { return m_swapChainExtent; }
    const std::vector<vk::Image>& GetImages() const { return m_swapChainImages; }
    const std::vector<vk::ImageView>& GetImageViews() const { return m_swapChainImageViews; }

    // Whether the images carry eTransferSrc, so a frame can be copied out of
    // one before it is presented. Decided each time the swapchain is built.
    bool IsReadable() const { return m_readable; }

    // The present mode in use ("Mailbox", "Fifo"), for a log line or a readout. The spelling is vk::to_string's and
    // core/PresentChoice.hpp's PresentModeName: SupersonicApp compares it with "Fifo" and "FifoRelaxed".
    const std::string& PresentModeName() const { return m_presentModeName; }

    // The modes the surface listed the last time the swapchain was built, in the engine's spelling and in the order the driver
    // gave them (only the four the engine knows: Immediate, Mailbox, Fifo, FifoRelaxed). Re-read at every build, so it follows a
    // window moved to another display. For a settings menu that greys a row out.
    const std::vector<std::string>& PresentModesOffered() const { return m_presentModesOffered; }

    // The preference the swapchain was last BUILT with, and whether a different one has been asked for since. SetPresentPreference
    // takes the request for the next build and costs nothing when it equals the preference in force (PresentSwitch): whoever
    // rebuilds (VulkanRenderer, at the top of DrawFrame) asks PreferenceOwed() and then Recreate()s. That a request equal to what
    // is in force is free is what lets a game call a setter every frame without freezing the picture: the frame a rebuild
    // happens in is not drawn.
    void SetPresentPreference(PresentPreference preference) { m_present.Request(preference); }
    PresentPreference Preference() const { return m_present.InForce(); }
    bool PreferenceOwed() const { return m_present.Owed(); }

    // How many swapchains this object has built: one from the constructor, one more for every Recreate (a resize, an
    // out-of-date acquire, a restored surface or a present preference). SupersonicApp polls it once per iteration, the way it
    // polls the extent, to tell WindowControl and DynamicResolution when the mode in force may have changed.
    uint32_t BuildCount() const { return m_buildCount; }

    void Recreate(Window& window);
    void Cleanup();

private:
    vk::SurfaceFormatKHR chooseSwapSurfaceFormat(const std::vector<vk::SurfaceFormatKHR>& availableFormats);
    vk::PresentModeKHR chooseSwapPresentMode(const std::vector<vk::PresentModeKHR>& availablePresentModes);
    vk::Extent2D chooseSwapExtent(const vk::SurfaceCapabilitiesKHR& capabilities, Window& window);

    void createSwapChain(Window& window);
    void createImageViews();

    VulkanDevice& m_deviceRef;
    vk::Device m_device{nullptr};

    vk::SwapchainKHR m_swapChain{nullptr};
    vk::Format m_swapChainImageFormat;
    vk::Extent2D m_swapChainExtent;
    std::string m_presentModeName{"Fifo"};
    std::vector<std::string> m_presentModesOffered;
    PresentSwitch m_present;
    uint32_t m_buildCount{0};

    std::vector<vk::Image> m_swapChainImages;
    std::vector<vk::ImageView> m_swapChainImageViews;

    bool m_wantReadable{false};
    bool m_readable{false};
};

} // namespace Supersonic
